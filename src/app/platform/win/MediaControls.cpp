// SPDX-License-Identifier: GPL-3.0-or-later
// System Media Transport Controls through C++/WinRT, for a classic desktop window.
#include "../MediaControls.h"

#include <windows.h>
#include <shcore.h>
#include <shlwapi.h>
#include <systemmediatransportcontrolsinterop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Storage.Streams.h>

#include <QtCore/QBuffer>
#include <QtCore/QMetaObject>
#include <QtGui/QWindow>

#include <chrono>

namespace opus::app::platform {

namespace {

namespace wm = winrt::Windows::Media;
namespace ws = winrt::Windows::Storage::Streams;
using winrt::Windows::Foundation::TimeSpan;

TimeSpan toTimeSpan(double seconds) {
    return std::chrono::duration_cast<TimeSpan>(std::chrono::duration<double>(seconds));
}

/// The system service can disappear under us (shell restart, session change): a failed update
/// only loses the card, it must never take the player down.
template <typename F>
void guarded(F&& update) noexcept {
    try {
        update();
    } catch (...) { // NOLINT(bugprone-empty-catch): intentionally ignored, see above
    }
}

winrt::hstring toHString(const QString& text) {
    return winrt::hstring(reinterpret_cast<const wchar_t*>(text.utf16()),
                          static_cast<winrt::hstring::size_type>(text.size()));
}

class SmtcMediaControls final : public MediaControls {
public:
    explicit SmtcMediaControls(wm::SystemMediaTransportControls smtc)
        : m_smtc(std::move(smtc)) {
        m_smtc.IsEnabled(true);
        m_smtc.IsPlayEnabled(true);
        m_smtc.IsPauseEnabled(true);
        m_smtc.IsNextEnabled(true);
        m_smtc.IsPreviousEnabled(true);
        m_smtc.PlaybackStatus(wm::MediaPlaybackStatus::Closed);
        // Both events arrive on a system thread: hop to the UI thread before telling anyone.
        m_buttons = m_smtc.ButtonPressed(
            [this](const auto&, const wm::SystemMediaTransportControlsButtonPressedEventArgs& args) {
                const auto button = args.Button();
                QMetaObject::invokeMethod(
                    this,
                    [this, button] {
                        switch (button) {
                        case wm::SystemMediaTransportControlsButton::Play:
                            emit playRequested();
                            break;
                        case wm::SystemMediaTransportControlsButton::Pause:
                            emit pauseRequested();
                            break;
                        case wm::SystemMediaTransportControlsButton::Next:
                            emit nextRequested();
                            break;
                        case wm::SystemMediaTransportControlsButton::Previous:
                            emit previousRequested();
                            break;
                        default:
                            break;
                        }
                    },
                    Qt::QueuedConnection);
            });
        m_seek = m_smtc.PlaybackPositionChangeRequested(
            [this](const auto&, const wm::PlaybackPositionChangeRequestedEventArgs& args) {
                const double seconds =
                    std::chrono::duration<double>(args.RequestedPlaybackPosition()).count();
                QMetaObject::invokeMethod(
                    this, [this, seconds] { emit seekRequested(seconds); }, Qt::QueuedConnection);
            });
    }

    ~SmtcMediaControls() override {
        guarded([this] {
            m_smtc.ButtonPressed(m_buttons);
            m_smtc.PlaybackPositionChangeRequested(m_seek);
            m_smtc.DisplayUpdater().ClearAll();
            m_smtc.IsEnabled(false);
        });
    }

    void setTrack(const QString& title, const QString& artist) override {
        guarded([&] {
            auto updater = m_smtc.DisplayUpdater();
            updater.Type(wm::MediaPlaybackType::Music);
            updater.MusicProperties().Title(toHString(title));
            updater.MusicProperties().Artist(toHString(artist));
            updater.Update();
        });
    }

    void setCover(const QImage& cover) override {
        guarded([&] {
            if (cover.isNull()) {
                applyCoverPng({});
                return;
            }
            QByteArray png;
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            cover.save(&buffer, "PNG");
            applyCoverPng(png);
        });
    }

    void setCoverPng(const QByteArray& png) override {
        guarded([&] { applyCoverPng(png); });
    }

    void setPlaying(bool hasTrack, bool playing) override {
        guarded([&] {
            m_smtc.PlaybackStatus(!hasTrack ? wm::MediaPlaybackStatus::Stopped
                                  : playing ? wm::MediaPlaybackStatus::Playing
                                            : wm::MediaPlaybackStatus::Paused);
        });
    }

    void setTimeline(double positionSeconds, double durationSeconds) override {
        guarded([&] {
            wm::SystemMediaTransportControlsTimelineProperties timeline;
            timeline.StartTime(TimeSpan::zero());
            timeline.MinSeekTime(TimeSpan::zero());
            timeline.EndTime(toTimeSpan(durationSeconds));
            timeline.MaxSeekTime(toTimeSpan(durationSeconds));
            timeline.Position(toTimeSpan(positionSeconds));
            m_smtc.UpdateTimelineProperties(timeline);
        });
    }

private:
    void applyCoverPng(const QByteArray& png) {
        auto updater = m_smtc.DisplayUpdater();
        if (png.isEmpty()) {
            updater.Thumbnail(nullptr);
            updater.Update();
            return;
        }
        // A COM stream over pre-encoded PNG bytes wrapped as a WinRT stream: zero encoding cost
        // on the UI thread (STA).
        winrt::com_ptr<IStream> stream;
        stream.attach(
            SHCreateMemStream(reinterpret_cast<const BYTE*>(png.constData()), static_cast<UINT>(png.size())));
        if (!stream) {
            return;
        }
        ws::IRandomAccessStream randomAccess{nullptr};
        if (FAILED(CreateRandomAccessStreamOverStream(stream.get(), BSOS_DEFAULT,
                                                      winrt::guid_of<ws::IRandomAccessStream>(),
                                                      winrt::put_abi(randomAccess)))) {
            return;
        }
        updater.Thumbnail(ws::RandomAccessStreamReference::CreateFromStream(randomAccess));
        updater.Update();
    }

    wm::SystemMediaTransportControls m_smtc;
    winrt::event_token m_buttons{};
    winrt::event_token m_seek{};
};

} // namespace

std::unique_ptr<MediaControls> MediaControls::create(QWindow* window) {
    if (window == nullptr) {
        return nullptr;
    }
    try {
        // Classic desktop windows reach SMTC through the interop interface, keyed by HWND.
        const auto interop = winrt::get_activation_factory<wm::SystemMediaTransportControls,
                                                           ISystemMediaTransportControlsInterop>();
        wm::SystemMediaTransportControls smtc{nullptr};
        winrt::check_hresult(interop->GetForWindow(reinterpret_cast<HWND>(window->winId()),
                                                   winrt::guid_of<wm::SystemMediaTransportControls>(),
                                                   winrt::put_abi(smtc)));
        return std::make_unique<SmtcMediaControls>(std::move(smtc));
    } catch (const winrt::hresult_error&) {
        return nullptr; // e.g. Windows N without the Media Feature Pack
    }
}

} // namespace opus::app::platform
