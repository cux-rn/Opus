// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/ParametricEq.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <string>

namespace opus::audio {

namespace {

constexpr double kPi = 3.14159265358979323846;

bool bandChangesSignal(const EqBand& band) {
    if (!band.enabled) {
        return false;
    }
    if (band.type == FilterType::LowPass || band.type == FilterType::HighPass ||
        band.type == FilterType::Notch) {
        return true;
    }
    return std::abs(band.gainDb) > 1e-4;
}

double sectionMagnitudeDb(double b0, double b1, double b2, double a1, double a2, double omega) {
    const double cos1 = std::cos(omega);
    const double sin1 = std::sin(omega);
    const double cos2 = std::cos(2.0 * omega);
    const double sin2 = std::sin(2.0 * omega);

    const double numRe = b0 + b1 * cos1 + b2 * cos2;
    const double numIm = -b1 * sin1 - b2 * sin2;
    const double denRe = 1.0 + a1 * cos1 + a2 * cos2;
    const double denIm = -a1 * sin1 - a2 * sin2;

    const double numSq = numRe * numRe + numIm * numIm;
    const double denSq = std::max(1e-24, denRe * denRe + denIm * denIm);
    return 10.0 * std::log10(std::max(1e-18, numSq / denSq));
}

std::string toUpperAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (const char ch : sv) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }
    return out;
}

bool parseDoubleToken(const std::string& token, double& out) {
    char* end = nullptr;
    const double v = std::strtod(token.c_str(), &end);
    if (end == token.c_str() || !std::isfinite(v)) {
        return false;
    }
    out = v;
    return true;
}

} // namespace

bool EqSettings::isActive() const {
    if (soloBandIndex >= 0 && static_cast<std::size_t>(soloBandIndex) < bands.size()) {
        return true;
    }
    if (!enabled) {
        return false;
    }
    if (std::abs(preampDb) > 1e-4) {
        return true;
    }
    return std::any_of(bands.begin(), bands.end(), bandChangesSignal);
}

std::vector<EqBand> defaultTenBandEq() {
    constexpr double kFreqs[10] = {31.0, 62.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0};
    std::vector<EqBand> bands;
    bands.reserve(10);
    for (const double f : kFreqs) {
        bands.push_back({true, FilterType::Peaking, f, 0.0, 1.41});
    }
    return bands;
}

EqSettings parseEqualizerApo(std::string_view text) {
    EqSettings out;
    bool parsedAny = false;
    std::istringstream lines{std::string(text)};
    std::string line;
    while (std::getline(lines, line)) {
        const auto comment = line.find('#');
        if (comment != std::string::npos) {
            line.resize(comment);
        }
        std::istringstream iss(line);
        std::vector<std::string> tokens;
        for (std::string tok; iss >> tok;) {
            tokens.push_back(std::move(tok));
        }
        if (tokens.size() < 2) {
            continue;
        }
        const std::string head = toUpperAscii(tokens[0]);
        if (head == "PREAMP:" || head == "PREAMP") {
            double db = 0.0;
            if (parseDoubleToken(tokens[1], db)) {
                out.preampDb = std::clamp(db, -24.0, 24.0);
                parsedAny = true;
            }
            continue;
        }
        if (head != "FILTER" && head != "FILTER:") {
            continue;
        }
        EqBand band;
        bool hasType = false;
        bool hasFreq = false;
        for (std::size_t i = 1; i < tokens.size(); ++i) {
            const std::string t = toUpperAscii(tokens[i]);
            if (t == "ON") {
                band.enabled = true;
            } else if (t == "OFF") {
                band.enabled = false;
            } else if (t == "PK" || t == "PEAKING") {
                band.type = FilterType::Peaking;
                hasType = true;
            } else if (t == "LSC" || t == "LS" || t == "LOWSHELF") {
                band.type = FilterType::LowShelf;
                hasType = true;
            } else if (t == "HSC" || t == "HS" || t == "HIGHSHELF") {
                band.type = FilterType::HighShelf;
                hasType = true;
            } else if (t == "LP" || t == "LPQ") {
                band.type = FilterType::LowPass;
                hasType = true;
            } else if (t == "HP" || t == "HPQ") {
                band.type = FilterType::HighPass;
                hasType = true;
            } else if (t == "NO" || t == "NOTCH") {
                band.type = FilterType::Notch;
                hasType = true;
            } else if (t == "FC" && i + 1 < tokens.size()) {
                double hz = 0.0;
                if (parseDoubleToken(tokens[i + 1], hz) && hz > 0.0) {
                    band.frequencyHz = std::clamp(hz, 10.0, 24000.0);
                    hasFreq = true;
                    ++i;
                }
            } else if (t == "GAIN" && i + 1 < tokens.size()) {
                double db = 0.0;
                if (parseDoubleToken(tokens[i + 1], db)) {
                    band.gainDb = std::clamp(db, -24.0, 24.0);
                    ++i;
                }
            } else if (t == "Q" && i + 1 < tokens.size()) {
                double q = 0.0;
                if (parseDoubleToken(tokens[i + 1], q) && q > 0.0) {
                    band.q = std::clamp(q, 0.1, 20.0);
                    ++i;
                }
            }
        }
        if (hasType && hasFreq) {
            out.bands.push_back(band);
            parsedAny = true;
        }
    }
    out.enabled = parsedAny;
    return out;
}

ParametricEq::ParametricEq(int sampleRate, int channels)
    : m_sampleRate(std::max(1, sampleRate))
    , m_channels(std::max(1, channels)) {}

ParametricEq::Coeffs ParametricEq::design(const EqBand& band, int sampleRate) {
    Coeffs c;
    if (!bandChangesSignal(band)) {
        return c;
    }
    const double sr = static_cast<double>(std::max(1, sampleRate));
    const double freq = std::clamp(band.frequencyHz, 10.0, sr * 0.49);
    const double q = std::clamp(band.q, 0.05, 30.0);
    const double gainDb = std::clamp(band.gainDb, -24.0, 24.0);

    const double w0 = 2.0 * kPi * freq / sr;
    const double cosw = std::cos(w0);
    const double sinw = std::sin(w0);
    const double alpha = sinw / (2.0 * q);
    const double aAmp = std::pow(10.0, gainDb / 40.0);

    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a0 = 1.0;
    double a1 = 0.0;
    double a2 = 0.0;

    switch (band.type) {
    case FilterType::Peaking:
        b0 = 1.0 + alpha * aAmp;
        b1 = -2.0 * cosw;
        b2 = 1.0 - alpha * aAmp;
        a0 = 1.0 + alpha / aAmp;
        a1 = -2.0 * cosw;
        a2 = 1.0 - alpha / aAmp;
        break;
    case FilterType::LowShelf: {
        const double k = 2.0 * std::sqrt(aAmp) * alpha;
        b0 = aAmp * ((aAmp + 1.0) - (aAmp - 1.0) * cosw + k);
        b1 = 2.0 * aAmp * ((aAmp - 1.0) - (aAmp + 1.0) * cosw);
        b2 = aAmp * ((aAmp + 1.0) - (aAmp - 1.0) * cosw - k);
        a0 = (aAmp + 1.0) + (aAmp - 1.0) * cosw + k;
        a1 = -2.0 * ((aAmp - 1.0) + (aAmp + 1.0) * cosw);
        a2 = (aAmp + 1.0) + (aAmp - 1.0) * cosw - k;
        break;
    }
    case FilterType::HighShelf: {
        const double k = 2.0 * std::sqrt(aAmp) * alpha;
        b0 = aAmp * ((aAmp + 1.0) + (aAmp - 1.0) * cosw + k);
        b1 = -2.0 * aAmp * ((aAmp - 1.0) + (aAmp + 1.0) * cosw);
        b2 = aAmp * ((aAmp + 1.0) + (aAmp - 1.0) * cosw - k);
        a0 = (aAmp + 1.0) - (aAmp - 1.0) * cosw + k;
        a1 = 2.0 * ((aAmp - 1.0) - (aAmp + 1.0) * cosw);
        a2 = (aAmp + 1.0) - (aAmp - 1.0) * cosw - k;
        break;
    }
    case FilterType::LowPass:
        b0 = (1.0 - cosw) * 0.5;
        b1 = 1.0 - cosw;
        b2 = (1.0 - cosw) * 0.5;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosw;
        a2 = 1.0 - alpha;
        break;
    case FilterType::HighPass:
        b0 = (1.0 + cosw) * 0.5;
        b1 = -(1.0 + cosw);
        b2 = (1.0 + cosw) * 0.5;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosw;
        a2 = 1.0 - alpha;
        break;
    case FilterType::Notch:
        b0 = 1.0;
        b1 = -2.0 * cosw;
        b2 = 1.0;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosw;
        a2 = 1.0 - alpha;
        break;
    }

    if (std::abs(a0) < 1e-18) {
        return c;
    }
    c.b0 = b0 / a0;
    c.b1 = b1 / a0;
    c.b2 = b2 / a0;
    c.a1 = a1 / a0;
    c.a2 = a2 / a0;
    c.bypass = false;
    return c;
}

ParametricEq::Coeffs ParametricEq::designBandPass(double frequencyHz, double q, int sampleRate) {
    Coeffs c;
    const double sr = static_cast<double>(std::max(1, sampleRate));
    const double freq = std::clamp(frequencyHz, 10.0, sr * 0.49);
    const double clampedQ = std::clamp(q, 0.5, 20.0);
    const double w0 = 2.0 * kPi * freq / sr;
    const double cosw = std::cos(w0);
    const double sinw = std::sin(w0);
    const double alpha = sinw / (2.0 * clampedQ);
    // Constant 0 dB peak gain bandpass (Audio EQ Cookbook) for clean unity-gain auditioning.
    const double a0 = 1.0 + alpha;
    if (std::abs(a0) < 1e-18) {
        return c;
    }
    c.b0 = alpha / a0;
    c.b1 = 0.0;
    c.b2 = -alpha / a0;
    c.a1 = (-2.0 * cosw) / a0;
    c.a2 = (1.0 - alpha) / a0;
    c.bypass = false;
    return c;
}

void ParametricEq::setSettings(const EqSettings& settings) {
    m_settings = settings;
    m_soloActive = settings.soloBandIndex >= 0 &&
                   static_cast<std::size_t>(settings.soloBandIndex) < settings.bands.size();
    m_active = settings.isActive();
    m_preampGain = std::pow(10.0, std::clamp(settings.preampDb, -24.0, 24.0) / 20.0);

    const auto ch = static_cast<std::size_t>(m_channels);
    if (m_soloActive) {
        const EqBand& b = settings.bands[static_cast<std::size_t>(settings.soloBandIndex)];
        m_soloSection.coeffs = designBandPass(b.frequencyHz, b.q, m_sampleRate);
        if (m_soloSection.state.size() != ch) {
            m_soloSection.state.assign(ch, {});
        }
    } else {
        m_soloSection.coeffs = {};
    }

    const std::size_t oldCount = m_sections.size();
    m_sections.resize(settings.bands.size());
    for (std::size_t i = 0; i < m_sections.size(); ++i) {
        m_sections[i].coeffs = design(settings.bands[i], m_sampleRate);
        if (i >= oldCount || m_sections[i].state.size() != ch) {
            m_sections[i].state.assign(ch, {});
        }
    }
}

void ParametricEq::reset() {
    for (Section& s : m_sections) {
        for (ChannelState& st : s.state) {
            st = {};
        }
    }
    for (ChannelState& st : m_soloSection.state) {
        st = {};
    }
}

void ParametricEq::process(std::span<double> interleaved) {
    if (!m_active || interleaved.empty()) {
        return;
    }
    const auto ch = static_cast<std::size_t>(m_channels);
    const std::size_t frames = interleaved.size() / ch;

    if (m_soloActive && !m_soloSection.coeffs.bypass) {
        const double b0 = m_soloSection.coeffs.b0;
        const double b1 = m_soloSection.coeffs.b1;
        const double b2 = m_soloSection.coeffs.b2;
        const double a1 = m_soloSection.coeffs.a1;
        const double a2 = m_soloSection.coeffs.a2;
        for (std::size_t c = 0; c < ch; ++c) {
            double z1 = m_soloSection.state[c].z1;
            double z2 = m_soloSection.state[c].z2;
            for (std::size_t f = 0; f < frames; ++f) {
                const std::size_t idx = f * ch + c;
                const double x = interleaved[idx];
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                interleaved[idx] = y;
            }
            m_soloSection.state[c].z1 = z1;
            m_soloSection.state[c].z2 = z2;
        }
        return;
    }

    if (m_preampGain != 1.0) {
        for (double& s : interleaved) {
            s *= m_preampGain;
        }
    }

    for (Section& section : m_sections) {
        if (section.coeffs.bypass) {
            continue;
        }
        const double b0 = section.coeffs.b0;
        const double b1 = section.coeffs.b1;
        const double b2 = section.coeffs.b2;
        const double a1 = section.coeffs.a1;
        const double a2 = section.coeffs.a2;

        for (std::size_t c = 0; c < ch; ++c) {
            double z1 = section.state[c].z1;
            double z2 = section.state[c].z2;
            for (std::size_t f = 0; f < frames; ++f) {
                const std::size_t idx = f * ch + c;
                const double x = interleaved[idx];
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                interleaved[idx] = y;
            }
            section.state[c].z1 = z1;
            section.state[c].z2 = z2;
        }
    }
}

double ParametricEq::magnitudeDbAt(double frequencyHz) const {
    if (!m_active) {
        return 0.0;
    }
    const double omega = 2.0 * kPi * std::clamp(frequencyHz, 1.0, m_sampleRate * 0.499) / m_sampleRate;
    if (m_soloActive && !m_soloSection.coeffs.bypass) {
        const Coeffs& c = m_soloSection.coeffs;
        return sectionMagnitudeDb(c.b0, c.b1, c.b2, c.a1, c.a2, omega);
    }
    double db = std::clamp(m_settings.preampDb, -24.0, 24.0);
    for (const Section& s : m_sections) {
        if (!s.coeffs.bypass) {
            db += sectionMagnitudeDb(s.coeffs.b0, s.coeffs.b1, s.coeffs.b2, s.coeffs.a1, s.coeffs.a2, omega);
        }
    }
    return db;
}

double ParametricEq::magnitudeDbAt(const EqSettings& settings, int sampleRate, double frequencyHz) {
    if (!settings.isActive()) {
        return 0.0;
    }
    const int sr = std::max(1, sampleRate);
    const double omega = 2.0 * kPi * std::clamp(frequencyHz, 1.0, sr * 0.499) / sr;
    if (settings.soloBandIndex >= 0 &&
        static_cast<std::size_t>(settings.soloBandIndex) < settings.bands.size()) {
        const EqBand& b = settings.bands[static_cast<std::size_t>(settings.soloBandIndex)];
        const Coeffs c = designBandPass(b.frequencyHz, b.q, sr);
        return c.bypass ? 0.0 : sectionMagnitudeDb(c.b0, c.b1, c.b2, c.a1, c.a2, omega);
    }
    double db = std::clamp(settings.preampDb, -24.0, 24.0);
    for (const EqBand& band : settings.bands) {
        const Coeffs c = design(band, sr);
        if (!c.bypass) {
            db += sectionMagnitudeDb(c.b0, c.b1, c.b2, c.a1, c.a2, omega);
        }
    }
    return db;
}

double ParametricEq::recommendedPreampDb(const EqSettings& settings, int sampleRate) {
    const int sr = std::max(8000, sampleRate);
    std::vector<Coeffs> activeCoeffs;
    activeCoeffs.reserve(settings.bands.size());
    for (const EqBand& band : settings.bands) {
        const Coeffs c = design(band, sr);
        if (!c.bypass) {
            activeCoeffs.push_back(c);
        }
    }
    if (activeCoeffs.empty()) {
        return 0.0;
    }

    const double fMin = 20.0;
    const double fMax = std::min(20000.0, sr * 0.495);
    auto evalDb = [&](double freqHz) {
        const double omega = 2.0 * kPi * std::clamp(freqHz, 1.0, sr * 0.499) / sr;
        double db = 0.0;
        for (const Coeffs& c : activeCoeffs) {
            db += sectionMagnitudeDb(c.b0, c.b1, c.b2, c.a1, c.a2, omega);
        }
        return db;
    };

    double maxPeakDb = 0.0;
    constexpr int kSteps = 256;
    const double ratio = fMax / fMin;
    for (int i = 0; i < kSteps; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSteps - 1);
        maxPeakDb = std::max(maxPeakDb, evalDb(fMin * std::pow(ratio, t)));
    }
    // Also probe every active band's exact center frequency so narrow high-Q boosts never slip
    // between log-spaced grid points.
    for (const EqBand& band : settings.bands) {
        if (band.enabled) {
            maxPeakDb = std::max(maxPeakDb, evalDb(band.frequencyHz));
        }
    }

    if (maxPeakDb <= 0.05) {
        return 0.0;
    }
    const double needed = -std::ceil(maxPeakDb * 10.0) / 10.0;
    return std::clamp(needed, -12.0, 0.0);
}

} // namespace opus::audio
