// SPDX-License-Identifier: GPL-3.0-or-later
// WASAPI event-driven output, shared and exclusive (ARCHITECTURE §4.3).
#include "opus/audio/AudioOutput.h"
#include "opus/audio/PlaybackClock.h"
#include "opus/audio/SampleConvert.h"

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

namespace opus::audio {

namespace {

using Microsoft::WRL::ComPtr;

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT / _PCM, spelled out to avoid the INITGUID dance.
constexpr GUID kSubtypeFloat{0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID kSubtypePcm{0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
// PKEY_Device_FriendlyName, spelled out: <functiondiscoverykeys_devpkey.h> is order-sensitive.
constexpr PROPERTYKEY kDeviceFriendlyName{
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
constexpr REFERENCE_TIME kHundredNsPerMs = 10'000;
constexpr double kHundredNsPerSecond = 10'000'000.0;

std::string narrow(const wchar_t* wide) {
    if (wide == nullptr) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    std::string out(size > 0 ? static_cast<std::size_t>(size - 1) : 0, '\0');
    if (size > 1) {
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), size, nullptr, nullptr);
    }
    return out;
}

std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(size > 0 ? static_cast<std::size_t>(size) : 0, L'\0');
    if (size > 0) {
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), size);
    }
    return out;
}

std::string deviceFriendlyName(IMMDevice* device) {
    if (device == nullptr) {
        return {};
    }
    ComPtr<IPropertyStore> props;
    std::string result;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
        PROPVARIANT name;
        PropVariantInit(&name);
        if (SUCCEEDED(props->GetValue(kDeviceFriendlyName, &name)) && name.vt == VT_LPWSTR) {
            result = narrow(name.pwszVal);
        }
        PropVariantClear(&name);
    }
    return result;
}

Error hresultError(const char* what, HRESULT hr) {
    char text[64];
    std::snprintf(text, sizeof(text), " (HRESULT 0x%08lX)", static_cast<unsigned long>(hr));
    const ErrorCode code = hr == AUDCLNT_E_DEVICE_IN_USE || hr == AUDCLNT_E_DEVICE_INVALIDATED
                               ? ErrorCode::DeviceUnavailable
                               : ErrorCode::Unsupported;
    return Error{code, std::string(what) + text};
}

DWORD channelMask(int channels) {
    switch (channels) {
    case 1:
        return SPEAKER_FRONT_CENTER;
    case 2:
        return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    case 6:
        return KSAUDIO_SPEAKER_5POINT1;
    case 8:
        return KSAUDIO_SPEAKER_7POINT1;
    default:
        return 0;
    }
}

WAVEFORMATEXTENSIBLE makeFormat(int sampleRate, int channels, DeviceSampleType type) {
    const WORD container = type == DeviceSampleType::Int16 ? 16 : 32;
    const WORD valid = type == DeviceSampleType::Int16 ? 16 : type == DeviceSampleType::Int24In32 ? 24 : 32;
    WAVEFORMATEXTENSIBLE format{};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = static_cast<WORD>(channels);
    format.Format.nSamplesPerSec = static_cast<DWORD>(sampleRate);
    format.Format.wBitsPerSample = container;
    format.Format.nBlockAlign = static_cast<WORD>(channels * container / 8);
    format.Format.nAvgBytesPerSec = format.Format.nSamplesPerSec * format.Format.nBlockAlign;
    format.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    format.Samples.wValidBitsPerSample = valid;
    format.dwChannelMask = channelMask(channels);
    format.SubFormat = type == DeviceSampleType::Float32 ? kSubtypeFloat : kSubtypePcm;
    return format;
}

/// Exclusive-mode formats to try, best first: the source's own sample format, so that an
/// unprocessed stream reaches the DAC bit for bit (PRODUCT §3.1, "位完美").
std::vector<DeviceSampleType> exclusiveCandidates(const OutputOptions& o) {
    using T = DeviceSampleType;
    if (o.sourceIsFloat) {
        return {T::Float32, T::Int32, T::Int24In32, T::Int16};
    }
    switch (o.sourceBits) {
    case 16:
        return {T::Int16, T::Int24In32, T::Int32, T::Float32};
    case 24:
        return {T::Int24In32, T::Int32, T::Float32};
    case 32:
        return {T::Int32, T::Float32, T::Int24In32};
    default: // lossy sources decode to floating point
        return {T::Float32, T::Int24In32, T::Int32, T::Int16};
    }
}

/// Keeps COM initialised for the lifetime of the object on the calling thread.
class ComScope {
public:
    ComScope()
        : m_hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(m_hr)) {
            CoUninitialize();
        }
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;

private:
    HRESULT m_hr; // RPC_E_CHANGED_MODE (an STA thread, e.g. Qt's GUI thread) is fine for our use
};

class WasapiOutput final : public AudioOutput {
public:
    ~WasapiOutput() override { close(); }

    Result<void> open(const OutputOptions& options) override;
    Result<void> start(RenderSource& source) override;
    void stop() override;
    void close() override;
    [[nodiscard]] OutputPosition position() const override;
    [[nodiscard]] std::string deviceName() const override { return m_deviceName; }
    [[nodiscard]] DeviceSampleType sampleType() const override { return m_type; }
    [[nodiscard]] double bufferLatencySeconds() const noexcept override {
        return (m_sampleRate > 0 && m_bufferFrames > 0)
                   ? static_cast<double>(m_bufferFrames) / static_cast<double>(m_sampleRate)
                   : 0.0;
    }

private:
    Result<void> activate();
    Result<void> initializeShared(const OutputOptions& options);
    Result<void> initializeExclusive(const OutputOptions& options);
    void renderLoop();
    bool fill(UINT32 frames) noexcept;

    ComScope m_com;
    ComPtr<IMMDevice> m_device;
    ComPtr<IAudioClient> m_client;
    ComPtr<IAudioRenderClient> m_render;
    ComPtr<IAudioClock> m_clock;
    HANDLE m_event = nullptr;
    UINT32 m_bufferFrames = 0;
    int m_channels = 0;
    int m_sampleRate = 0;
    bool m_exclusive = false;
    DeviceSampleType m_type = DeviceSampleType::Float32;
    std::vector<float> m_scratch; ///< Render target when the device format is not float32.
    std::string m_deviceName;

    std::thread m_thread;
    std::atomic_bool m_running{false};
    RenderSource* m_source = nullptr;
};

Result<void> WasapiOutput::activate() {
    m_client.Reset();
    const HRESULT hr = m_device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                          reinterpret_cast<void**>(m_client.GetAddressOf()));
    if (FAILED(hr)) {
        return tl::unexpected(hresultError("cannot activate audio client", hr));
    }
    return {};
}

Result<void> WasapiOutput::open(const OutputOptions& options) {
    close();
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr =
        CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) {
        return tl::unexpected(hresultError("cannot create device enumerator", hr));
    }
    if (!options.deviceId.empty()) {
        hr = enumerator->GetDevice(widen(options.deviceId).c_str(), &m_device);
        if (m_device) {
            // GetDevice() still succeeds for unplugged/disabled endpoints; verify DEVICE_STATE_ACTIVE
            // so unplugging a previously chosen headphone/DAC gracefully falls back to default output.
            DWORD state = 0;
            if (FAILED(m_device->GetState(&state)) || state != DEVICE_STATE_ACTIVE) {
                m_device.Reset();
            }
        }
    }
    if (!m_device) {
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &m_device);
    }
    if (FAILED(hr)) {
        return tl::unexpected(hresultError("no output device available", hr));
    }
    m_deviceName = deviceFriendlyName(m_device.Get());
    if (auto activated = activate(); !activated) {
        return activated;
    }

    m_channels = options.channels;
    m_sampleRate = options.sampleRate;
    m_exclusive = options.mode == ShareMode::Exclusive;
    auto initialized = m_exclusive ? initializeExclusive(options) : initializeShared(options);
    if (!initialized) {
        return initialized;
    }

    m_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (m_event == nullptr || FAILED(m_client->SetEventHandle(m_event)) ||
        FAILED(m_client->GetBufferSize(&m_bufferFrames)) ||
        FAILED(m_client->GetService(IID_PPV_ARGS(&m_render))) ||
        FAILED(m_client->GetService(IID_PPV_ARGS(&m_clock)))) {
        return makeError(ErrorCode::DeviceUnavailable, "cannot set up the render stream");
    }
    m_scratch.assign(static_cast<std::size_t>(m_bufferFrames) * static_cast<std::size_t>(m_channels), 0.0f);
    return {};
}

Result<void> WasapiOutput::initializeShared(const OutputOptions& options) {
    m_type = DeviceSampleType::Float32;
    const WAVEFORMATEXTENSIBLE format = makeFormat(options.sampleRate, options.channels, m_type);
    // Let Windows convert rate and channel layout to the mix format. A dedicated high-quality
    // resampler (soxr) replaces this in the DSP graph later (ARCHITECTURE §4.1).
    const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                        AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    const HRESULT hr =
        m_client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, options.bufferMilliseconds * kHundredNsPerMs, 0,
                             reinterpret_cast<const WAVEFORMATEX*>(&format), nullptr);
    if (FAILED(hr)) {
        return tl::unexpected(hresultError("cannot initialise shared stream", hr));
    }
    return {};
}

Result<void> WasapiOutput::initializeExclusive(const OutputOptions& options) {
    bool found = false;
    WAVEFORMATEXTENSIBLE format{};
    for (const DeviceSampleType type : exclusiveCandidates(options)) {
        format = makeFormat(options.sampleRate, options.channels, type);
        if (m_client->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                        reinterpret_cast<const WAVEFORMATEX*>(&format), nullptr) == S_OK) {
            m_type = type;
            found = true;
            break;
        }
    }
    if (!found) {
        return makeError(ErrorCode::Unsupported,
                         "the device does not accept " + std::to_string(options.sampleRate) + " Hz / " +
                             std::to_string(options.channels) + " ch in exclusive mode");
    }

    REFERENCE_TIME defaultPeriod = 0;
    REFERENCE_TIME minimumPeriod = 0;
    m_client->GetDevicePeriod(&defaultPeriod, &minimumPeriod);
    REFERENCE_TIME period =
        std::max<REFERENCE_TIME>(minimumPeriod, options.bufferMilliseconds * kHundredNsPerMs);
    const auto* wave = reinterpret_cast<const WAVEFORMATEX*>(&format);
    HRESULT hr = m_client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period,
                                      period, wave, nullptr);
    if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
        // The driver wants a period that is a whole number of its own blocks: use the size it
        // proposed, on a fresh client (a failed Initialize cannot be retried on the same one).
        UINT32 frames = 0;
        m_client->GetBufferSize(&frames);
        period = static_cast<REFERENCE_TIME>(kHundredNsPerSecond * frames / options.sampleRate + 0.5);
        if (auto activated = activate(); !activated) {
            return activated;
        }
        hr = m_client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period,
                                  period, wave, nullptr);
    }
    if (FAILED(hr)) {
        return tl::unexpected(hresultError("cannot initialise exclusive stream", hr));
    }
    return {};
}

Result<void> WasapiOutput::start(RenderSource& source) {
    if (!m_client) {
        return makeError(ErrorCode::InvalidArgument, "start() before open()");
    }
    stop();
    m_source = &source;
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread([this] { renderLoop(); });
    return {};
}

bool WasapiOutput::fill(UINT32 frames) noexcept {
    if (frames == 0) {
        return true;
    }
    BYTE* data = nullptr;
    const HRESULT getHr = m_render->GetBuffer(frames, &data);
    if (FAILED(getHr)) {
        return getHr != AUDCLNT_E_DEVICE_INVALIDATED && getHr != AUDCLNT_E_SERVICE_NOT_RUNNING;
    }
    const std::size_t samples = static_cast<std::size_t>(frames) * static_cast<std::size_t>(m_channels);
    if (m_type == DeviceSampleType::Float32) {
        m_source->render(std::span<float>(reinterpret_cast<float*>(data), samples));
    } else {
        const std::span<float> scratch(m_scratch.data(), samples);
        m_source->render(scratch);
        convertFromFloat(scratch, data, m_type);
    }
    const HRESULT relHr = m_render->ReleaseBuffer(frames, 0);
    return relHr != AUDCLNT_E_DEVICE_INVALIDATED && relHr != AUDCLNT_E_SERVICE_NOT_RUNNING;
}

void WasapiOutput::renderLoop() {
    ComScope com;
    DWORD taskIndex = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

    if (fill(m_bufferFrames) && SUCCEEDED(m_client->Start())) {
        while (m_running.load(std::memory_order_acquire)) {
            if (WaitForSingleObject(m_event, 200) != WAIT_OBJECT_0) {
                continue;
            }
            if (m_exclusive) {
                if (!fill(m_bufferFrames)) { // exclusive event mode: the whole buffer, every period
                    break;
                }
                continue;
            }
            UINT32 padding = 0;
            if (FAILED(m_client->GetCurrentPadding(&padding))) {
                break; // device lost; the owner notices through position() not advancing
            }
            if (!fill(m_bufferFrames - padding)) {
                break;
            }
        }
        m_client->Stop();
    }
    if (mmcss != nullptr) {
        AvRevertMmThreadCharacteristics(mmcss);
    }
}

void WasapiOutput::stop() {
    if (!m_thread.joinable()) {
        return;
    }
    m_running.store(false, std::memory_order_release);
    SetEvent(m_event);
    m_thread.join();
    m_client->Reset();
}

void WasapiOutput::close() {
    stop();
    m_clock.Reset();
    m_render.Reset();
    m_client.Reset();
    m_device.Reset();
    if (m_event != nullptr) {
        CloseHandle(m_event);
        m_event = nullptr;
    }
}

OutputPosition WasapiOutput::position() const {
    OutputPosition result;
    if (!m_clock) {
        return result;
    }
    UINT64 frequency = 0;
    UINT64 position = 0;
    UINT64 qpc100ns = 0;
    if (SUCCEEDED(m_clock->GetFrequency(&frequency)) && frequency > 0 &&
        SUCCEEDED(m_clock->GetPosition(&position, &qpc100ns))) {
        double secs = static_cast<double>(position) / static_cast<double>(frequency);
        const double nowHost = PlaybackClock::monotonicHostSeconds();
        result.hostTimeSeconds = nowHost;
        // WASAPI reports pu64QPCPosition in 100-nanosecond units (1e-7 s) on the QPC timebase.
        // Extrapolate smoothly between discrete hardware buffer interrupts while playing,
        // bounded to 120 ms so a waking or stalled endpoint never runs away (ARCHITECTURE §4.2).
        if (m_running.load(std::memory_order_acquire) && position > 0 && qpc100ns > 0) {
            const double qpcSeconds = static_cast<double>(qpc100ns) * 1e-7;
            const double delta = nowHost - qpcSeconds;
            if (delta > 0.0 && delta <= 0.120) {
                secs += delta;
                result.extrapolated = true;
            }
        }
        result.seconds = secs;
        result.framesPlayed = static_cast<std::int64_t>(secs * m_sampleRate + 0.5);
    }
    return result;
}

} // namespace

std::unique_ptr<AudioOutput> AudioOutput::createDefault() {
    return std::make_unique<WasapiOutput>();
}

std::vector<OutputDeviceInfo> AudioOutput::listDevices() {
    std::vector<OutputDeviceInfo> out;
    ComScope com;
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(
            CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
        return out;
    }
    std::string defaultId;
    ComPtr<IMMDevice> defaultDev;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defaultDev))) {
        LPWSTR rawId = nullptr;
        if (SUCCEEDED(defaultDev->GetId(&rawId)) && rawId != nullptr) {
            defaultId = narrow(rawId);
            CoTaskMemFree(rawId);
        }
    }
    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection))) {
        return out;
    }
    UINT count = 0;
    if (FAILED(collection->GetCount(&count))) {
        return out;
    }
    out.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(i, &dev)) || !dev) {
            continue;
        }
        LPWSTR rawId = nullptr;
        std::string id;
        if (SUCCEEDED(dev->GetId(&rawId)) && rawId != nullptr) {
            id = narrow(rawId);
            CoTaskMemFree(rawId);
        }
        std::string name = deviceFriendlyName(dev.Get());
        if (!id.empty() && !name.empty()) {
            out.push_back({id, std::move(name), id == defaultId});
        }
    }
    return out;
}

namespace {

class WasapiNotificationClient final : public IMMNotificationClient {
public:
    explicit WasapiNotificationClient(std::function<void(bool)> callback)
        : m_callback(std::move(callback)) {}

    void deactivate() noexcept { m_alive.store(false, std::memory_order_release); }

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++m_refs); }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = static_cast<ULONG>(--m_refs);
        if (n == 0) {
            delete this;
        }
        return n;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (ppvObject == nullptr) {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppvObject = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        notify(false);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        notify(false);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        notify(false);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) {
            notify(true);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    void notify(bool defaultChanged) {
        if (m_alive.load(std::memory_order_acquire) && m_callback) {
            m_callback(defaultChanged);
        }
    }

    std::atomic<long> m_refs{1};
    std::atomic<bool> m_alive{true};
    std::function<void(bool)> m_callback;
};

class WasapiDeviceWatcher final : public AudioOutput::DeviceWatcher {
public:
    explicit WasapiDeviceWatcher(std::function<void(bool)> callback) {
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    IID_PPV_ARGS(&m_enumerator)))) {
            return;
        }
        m_client = new WasapiNotificationClient(std::move(callback));
        if (FAILED(m_enumerator->RegisterEndpointNotificationCallback(m_client))) {
            m_client->Release();
            m_client = nullptr;
        }
    }

    ~WasapiDeviceWatcher() override {
        if (m_client != nullptr) {
            m_client->deactivate();
            if (m_enumerator) {
                m_enumerator->UnregisterEndpointNotificationCallback(m_client);
            }
            m_client->Release();
            m_client = nullptr;
        }
    }

private:
    ComScope m_com;
    ComPtr<IMMDeviceEnumerator> m_enumerator;
    WasapiNotificationClient* m_client = nullptr;
};

} // namespace

std::unique_ptr<AudioOutput::DeviceWatcher>
AudioOutput::watchDevices(std::function<void(bool defaultDeviceChanged)> onChanged) {
    return std::make_unique<WasapiDeviceWatcher>(std::move(onChanged));
}

} // namespace opus::audio
