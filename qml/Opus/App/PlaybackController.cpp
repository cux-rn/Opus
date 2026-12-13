// SPDX-License-Identifier: GPL-3.0-or-later
#include "PlaybackController.h"

#include "AppSettings.h"
#include "CoverAccent.h"
#include "Fonts.h"
#include "LibraryModel.h"
#include "UserLibrary.h"
#include "opus/audio/AbxSession.h"
#include "opus/audio/AudioClipExporter.h"
#include "opus/audio/AudioMetrics.h"
#include "opus/audio/BeatGridEstimator.h"
#include "opus/audio/ContainerPluginRegistry.h"
#include "opus/audio/Crossfeed.h"
#include "opus/audio/HeadphoneDatabase.h"
#include "opus/audio/LoudnessAnalyzer.h"
#include "opus/audio/ParametricEq.h"
#include "opus/audio/PlayOrder.h"
#include "opus/audio/Player.h"
#include "opus/audio/SpectrumAnalyzer.h"
#include "opus/audio/TagWriter.h"
#include "opus/audio/Tags.h"
#include "opus/audio/TestSignalGenerator.h"
#include "opus/audio/WaveformExtractor.h"
#include "opus/library/AutoMixPlanner.h"
#include "opus/library/LibraryDatabase.h"
#include "opus/library/TapTempo.h"
#include "opus/sources/MalodyChartParser.h"
#include "opus/sources/OsuFileParser.h"
#include "opus/sources/OsuHitsoundParser.h"

#include <QtCore/QBuffer>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QRandomGenerator>
#include <QtCore/QSaveFile>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QThreadPool>
#include <QtCore/QTimer>
#include <QtCore/QVariantMap>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <memory>
#include <optional>
#include <random>

#ifdef _WIN32
#include <objbase.h>
#include <shlobj.h>
#endif

namespace opus::ui {

namespace {

constexpr int kTickMs = 33;       // state snapshots while playing
constexpr int kGaplessAhead = 30; // songs handed to the Player's own queue, so they join without a gap
constexpr int kUpNextShown = 100; // songs the Up Next panel lists
constexpr double kVolumeRangeDb = 50.0;

bool g_silentOutput = false; // set once in main() before any thread starts

QString settingsFile() {
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) +
           QStringLiteral("/settings.ini");
}

std::filesystem::path libraryDbPath() {
    const QString path =
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/library.db");
    return std::filesystem::path(path.toStdWString());
}

std::filesystem::path libraryDbPathFor(const LibraryModel* library) {
    const QString fileName = library != nullptr ? LibraryModel::profileDbFileName(library->activeProfile())
                                                : QStringLiteral("library.db");
    const QString path = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + u'/' + fileName;
    return std::filesystem::path(path.toStdWString());
}

std::string normalizePathKey(const QString& path) {
    QString norm = QDir::fromNativeSeparators(path).trimmed().toLower();
    while (norm.size() > 3 && norm.endsWith(u'/')) {
        norm.chop(1);
    }
    const QByteArray utf8 = norm.toUtf8();
    return {utf8.constData(), static_cast<std::size_t>(utf8.size())};
}

std::string beatGridCacheKeyFor(const QString& path, double cueStart, double cueEnd) {
    std::string key = normalizePathKey(path);
    if (cueStart > 0.0 || cueEnd >= 0.0) {
        key += "#" + std::to_string(static_cast<std::int64_t>(std::llround(cueStart * 1000.0)));
    }
    return key;
}

std::string serializeBeatSegments(const QVariantList& points) {
    QStringList parts;
    parts.reserve(points.size());
    for (const QVariant& v : points) {
        const QVariantMap m = v.toMap();
        const double timeMs = m.value(QStringLiteral("timeMs")).toDouble();
        const double beatLen = m.value(QStringLiteral("beatLengthMs")).toDouble();
        const int meter = std::clamp(m.value(QStringLiteral("meter"), 4).toInt(), 1, 16);
        if (!std::isfinite(timeMs) || !std::isfinite(beatLen) || beatLen < 150.0 || beatLen > 1500.0) {
            continue;
        }
        parts.push_back(QString::number(timeMs, 'f', 3) + u',' + QString::number(beatLen, 'f', 4) + u',' +
                        QString::number(meter));
    }
    return parts.join(u';').toStdString();
}

QVariantList deserializeBeatSegments(std::string_view blob) {
    QVariantList out;
    if (blob.empty()) {
        return out;
    }
    const QString text = QString::fromUtf8(blob.data(), static_cast<qsizetype>(blob.size()));
    const QStringList entries = text.split(u';', Qt::SkipEmptyParts);
    out.reserve(entries.size());
    for (const QString& entry : entries) {
        const QStringList fields = entry.split(u',');
        if (fields.size() < 2) {
            continue;
        }
        bool okT = false;
        bool okB = false;
        const double timeMs = fields[0].toDouble(&okT);
        const double beatLen = fields[1].toDouble(&okB);
        const int meter = fields.size() >= 3 ? std::clamp(fields[2].toInt(), 1, 16) : 4;
        if (!okT || !okB || !std::isfinite(timeMs) || !std::isfinite(beatLen) || beatLen < 150.0 ||
            beatLen > 1500.0) {
            continue;
        }
        out.append(QVariantMap{{QStringLiteral("timeMs"), timeMs},
                               {QStringLiteral("beatLengthMs"), beatLen},
                               {QStringLiteral("meter"), meter}});
    }
    return out;
}

/// Slider position (0..1) to gain: even steps in decibels over 50 dB, silence at 0.
double gainFor(double volume) {
    return volume <= 0.0 ? 0.0 : std::pow(10.0, (volume - 1.0) * kVolumeRangeDb / 20.0);
}

/// "FLAC · 24 bit / 96 kHz", "DSD64 · 2.82 MHz", "MP3 · 320 kbps · 44.1 kHz" (DESIGN_SYSTEM §11).
QString describe(const audio::SourceFormat& f) {
    const QString codec = QString::fromStdString(f.codec).toUpper().remove(QStringLiteral("FLOAT"));
    if (codec.startsWith(QLatin1String("DSD")) && f.sampleRate > 0) {
        const double dsdMhz = (static_cast<double>(f.sampleRate) * 8.0) / 1'000'000.0;
        return codec + QStringLiteral(" · %1 MHz").arg(dsdMhz, 0, 'f', 2);
    }
    const QString rate = QString::number(f.sampleRate / 1000.0, 'g', 4) + QStringLiteral(" kHz");
    if (f.lossless && f.bitsPerSample > 0) {
        return codec + QStringLiteral(" · %1 bit / ").arg(f.bitsPerSample) + rate;
    }
    if (f.bitRate > 0) {
        return codec + QStringLiteral(" · %1 kbps · ").arg(f.bitRate / 1000) + rate;
    }
    return codec + QStringLiteral(" · ") + rate;
}

QString sampleTypeName(audio::DeviceSampleType type) {
    switch (type) {
    case audio::DeviceSampleType::Int16:
        return QStringLiteral("16 bit PCM");
    case audio::DeviceSampleType::Int24In32:
        return QStringLiteral("24 bit PCM");
    case audio::DeviceSampleType::Int32:
        return QStringLiteral("32 bit PCM");
    case audio::DeviceSampleType::Float32:
        return QStringLiteral("32 bit Float");
    }
    return QStringLiteral("32 bit Float");
}

double normalizeSpeed(double speed) {
    speed = std::round(std::clamp(speed, 0.25, 4.0) * 100.0) / 100.0;
    return std::abs(speed - 1.0) < 1e-4 ? 1.0 : speed;
}

audio::StretchAlgorithm toStretchAlgorithm(const QString& name) {
    return name == QStringLiteral("signalsmith") ? audio::StretchAlgorithm::Signalsmith
                                                 : audio::StretchAlgorithm::RubberBandR3;
}

audio::CrossfeedPreset toCrossfeedPreset(const QString& name) {
    if (name == QStringLiteral("default")) {
        return audio::CrossfeedPreset::Default;
    }
    if (name == QStringLiteral("chumoy")) {
        return audio::CrossfeedPreset::ChuMoy;
    }
    if (name == QStringLiteral("janmeier")) {
        return audio::CrossfeedPreset::JanMeier;
    }
    return audio::CrossfeedPreset::Off;
}

QString normalizeCrossfeedName(const QString& name) {
    if (name == QStringLiteral("default") || name == QStringLiteral("chumoy") ||
        name == QStringLiteral("janmeier")) {
        return name;
    }
    return QStringLiteral("off");
}

audio::NightDynamicsMode toNightDynamicsMode(const QString& name) {
    if (name == QStringLiteral("gentle")) {
        return audio::NightDynamicsMode::Gentle;
    }
    if (name == QStringLiteral("night")) {
        return audio::NightDynamicsMode::Night;
    }
    return audio::NightDynamicsMode::Off;
}

QString normalizeNightDynamicsName(const QString& name) {
    if (name == QStringLiteral("gentle") || name == QStringLiteral("night")) {
        return name;
    }
    return QStringLiteral("off");
}

audio::MonitorMode toMonitorMode(const QString& name) {
    if (name == QStringLiteral("invert")) {
        return audio::MonitorMode::Invert;
    }
    if (name == QStringLiteral("mid")) {
        return audio::MonitorMode::MidSolo;
    }
    if (name == QStringLiteral("side")) {
        return audio::MonitorMode::SideSolo;
    }
    if (name == QStringLiteral("left")) {
        return audio::MonitorMode::LeftSolo;
    }
    if (name == QStringLiteral("right")) {
        return audio::MonitorMode::RightSolo;
    }
    return audio::MonitorMode::Stereo;
}

QString normalizeMonitorModeName(const QString& name) {
    if (name == QStringLiteral("invert") || name == QStringLiteral("mid") || name == QStringLiteral("side") ||
        name == QStringLiteral("left") || name == QStringLiteral("right")) {
        return name;
    }
    return QStringLiteral("stereo");
}

QString formatFrequencyLabel(double hz) {
    if (hz >= 1000.0) {
        const double khz = hz / 1000.0;
        return std::abs(khz - std::round(khz)) < 0.05 ? QStringLiteral("%1k").arg(std::llround(khz))
                                                      : QStringLiteral("%1k").arg(khz, 0, 'f', 1);
    }
    return QString::number(std::llround(hz));
}

QString serializeEqBands(const std::vector<audio::EqBand>& bands) {
    QJsonArray arr;
    for (const audio::EqBand& b : bands) {
        QJsonObject obj;
        obj.insert(QStringLiteral("e"), b.enabled);
        obj.insert(QStringLiteral("t"), static_cast<int>(b.type));
        obj.insert(QStringLiteral("f"), b.frequencyHz);
        obj.insert(QStringLiteral("g"), b.gainDb);
        obj.insert(QStringLiteral("q"), b.q);
        arr.append(obj);
    }
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

std::vector<audio::EqBand> deserializeEqBands(const QString& json) {
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isArray() || doc.array().isEmpty()) {
        return audio::defaultTenBandEq();
    }
    std::vector<audio::EqBand> bands;
    for (const QJsonValue& val : doc.array()) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        audio::EqBand b;
        b.enabled = obj.value(QStringLiteral("e")).toBool(true);
        const int typeIdx = std::clamp(obj.value(QStringLiteral("t")).toInt(0), 0, 5);
        b.type = static_cast<audio::FilterType>(typeIdx);
        b.frequencyHz = std::clamp(obj.value(QStringLiteral("f")).toDouble(1000.0), 10.0, 24000.0);
        b.gainDb = std::clamp(obj.value(QStringLiteral("g")).toDouble(0.0), -18.0, 18.0);
        b.q = std::clamp(obj.value(QStringLiteral("q")).toDouble(1.41), 0.1, 20.0);
        bands.push_back(b);
    }
    return bands.empty() ? audio::defaultTenBandEq() : bands;
}

audio::DsdRate toDsdRate(const QString& mode) {
    if (mode == QStringLiteral("dsd64")) {
        return audio::DsdRate::Dsd64;
    }
    if (mode == QStringLiteral("dsd128")) {
        return audio::DsdRate::Dsd128;
    }
    return audio::DsdRate::Off;
}

QString normalizeSilenceSkipName(const QString& mode) {
    const QString low = mode.trimmed().toLower();
    if (low == QLatin1String("edges") || low == QLatin1String("all")) {
        return low;
    }
    return QStringLiteral("off");
}

audio::SilenceSkipMode toSilenceSkipMode(const QString& mode) {
    if (mode == QLatin1String("edges")) {
        return audio::SilenceSkipMode::EdgesOnly;
    }
    if (mode == QLatin1String("all")) {
        return audio::SilenceSkipMode::AllSilence;
    }
    return audio::SilenceSkipMode::Off;
}

QVariantList buildSignalPath(const QString& formatText, bool hdcdActive, audio::SilenceSkipMode silenceSkip,
                             bool hitsoundActive, bool hitsoundCustomSamples, double hitsoundGain,
                             double replayGainDb, const QString& replayGainMode, double speed,
                             double pitchSemitones, bool preservePitch, const QString& stretchAlgorithm,
                             const audio::EqSettings& eq, const audio::ConvolverSettings& convolver,
                             const audio::SpatialSettings& spatial, int sourceRate, int outputRate,
                             double limiterCeilingDb, audio::DsdRate dsdRate, audio::DitherMode ditherMode,
                             int ditherBits, double gain, bool exclusive, audio::DeviceSampleType deviceType,
                             const QString& deviceName, const QString& secondaryDeviceName = {},
                             int secondaryDelayMs = 0) {
    QVariantList nodes;
    const auto addNode = [&nodes](const char* kind, const QString& detail, bool processed = false) {
        nodes.append(QVariantMap{{QStringLiteral("kind"), QString::fromLatin1(kind)},
                                 {QStringLiteral("detail"), detail},
                                 {QStringLiteral("processed"), processed}});
    };
    addNode("source", formatText);
    addNode("decoder", QStringLiteral("FFmpeg → 64 bit Float"));
    if (hdcdActive) {
        addNode("hdcd", QStringLiteral("20-bit Peak / Low-Level Range Expand"), true);
    }
    if (silenceSkip != audio::SilenceSkipMode::Off) {
        addNode("silence",
                silenceSkip == audio::SilenceSkipMode::AllSilence
                    ? QStringLiteral("All Silence > 0.5 s (−55 dBFS)")
                    : QStringLiteral("Intro / Outro Edges (−55 dBFS)"),
                true);
    }
    const bool rgActive = std::abs(replayGainDb) > 0.01;
    const bool speedActive = std::abs(speed - 1.0) > 0.001;
    const bool pitchActive = std::abs(pitchSemitones) > 0.01;
    const bool eqActive = eq.isActive();
    const bool convolverActive = convolver.isActive();
    const bool spatialActive = spatial.isActive();
    if (rgActive) {
        const QString modeLabel =
            replayGainMode == QStringLiteral("album") ? QStringLiteral("Album") : QStringLiteral("Track");
        const QString sign = replayGainDb >= 0.0 ? QStringLiteral("+") : QString();
        addNode("replaygain",
                QStringLiteral("%1 · %2%3 dB").arg(modeLabel).arg(sign).arg(replayGainDb, 0, 'f', 1), true);
    }
    if (hitsoundActive) {
        addNode("hitsound",
                QStringLiteral("%1 · %2%")
                    .arg(hitsoundCustomSamples ? QStringLiteral("Beatmap Samples")
                                               : QStringLiteral("Procedural Synth"))
                    .arg(static_cast<int>(std::llround(hitsoundGain * 100.0))),
                true);
    }
    if (speedActive || pitchActive) {
        if (preservePitch || pitchActive) {
            const QString engine = stretchAlgorithm == QStringLiteral("signalsmith")
                                       ? QStringLiteral("Signalsmith Stretch")
                                       : QStringLiteral("Rubber Band R3");
            QStringList details;
            if (speedActive) {
                details.append(QStringLiteral("%1×").arg(speed, 0, 'f', 2));
            }
            if (pitchActive) {
                const QString sign = pitchSemitones >= 0.0 ? QStringLiteral("+") : QString();
                details.append(QStringLiteral("%1%2 st").arg(sign).arg(pitchSemitones, 0, 'f', 1));
            } else {
                details.append(QStringLiteral("pitch kept"));
            }
            addNode("speed", engine + QStringLiteral(" · ") + details.join(QStringLiteral(" · ")), true);
        } else {
            const double semitones = 12.0 * std::log2(speed);
            const QString sign = semitones >= 0.0 ? QStringLiteral("+") : QString();
            addNode("speed",
                    QStringLiteral("soxr HQ VR · %1× (%2%3 st)")
                        .arg(speed, 0, 'f', 2)
                        .arg(sign)
                        .arg(semitones, 0, 'f', 1),
                    true);
        }
    }
    if (eqActive) {
        const QString preamp = std::abs(eq.preampDb) > 0.05
                                   ? QStringLiteral(" · %1%2 dB")
                                         .arg(eq.preampDb > 0 ? QStringLiteral("+") : QString())
                                         .arg(eq.preampDb, 0, 'f', 1)
                                   : QString();
        addNode("eq", QStringLiteral("%1-band PEQ%2 · 64 bit Float").arg(eq.bands.size()).arg(preamp), true);
    }
    if (convolverActive) {
        const QString irName = QFileInfo(QString::fromStdWString(convolver.irPath.wstring())).fileName();
        const int wetPct = static_cast<int>(std::llround(convolver.wetMix * 100.0));
        addNode("convolver", QStringLiteral("%1 · %2% wet").arg(irName).arg(wetPct), true);
    }
    if (spatialActive) {
        QStringList parts;
        const double vocalAmt = spatial.effectiveVocalReduction();
        if (vocalAmt > 0.005) {
            const int pct = static_cast<int>(std::llround(vocalAmt * 100.0));
            parts.append(pct >= 99 ? QStringLiteral("Vocal Remover (Karaoke · 140 Hz Bass Keep)")
                                   : QStringLiteral("Vocal Reduction %1% (140 Hz Bass Keep)").arg(pct));
        }
        if (spatial.nightDynamics == audio::NightDynamicsMode::Gentle) {
            parts.append(QStringLiteral("Night Dynamics (Gentle 2.5:1)"));
        } else if (spatial.nightDynamics == audio::NightDynamicsMode::Night) {
            parts.append(QStringLiteral("Night Dynamics (Night 4.0:1)"));
        }
        if (spatial.tubeWarmth > 0.005) {
            parts.append(QStringLiteral("Tube Warmth %1%")
                             .arg(static_cast<int>(std::llround(spatial.tubeWarmth * 100.0))));
        }
        switch (spatial.monitorMode) {
        case audio::MonitorMode::Invert:
            parts.append(QStringLiteral("Polarity 180° Invert"));
            break;
        case audio::MonitorMode::MidSolo:
            parts.append(QStringLiteral("Mid Solo"));
            break;
        case audio::MonitorMode::SideSolo:
            parts.append(QStringLiteral("Side Solo"));
            break;
        case audio::MonitorMode::LeftSolo:
            parts.append(QStringLiteral("Left Solo"));
            break;
        case audio::MonitorMode::RightSolo:
            parts.append(QStringLiteral("Right Solo"));
            break;
        case audio::MonitorMode::Stereo:
            break;
        }
        if (spatial.monoBassHz > 0) {
            parts.append(QStringLiteral("Mono Bass %1 Hz").arg(spatial.monoBassHz));
        }
        if (std::abs(spatial.channelDelayMs) > 0.005) {
            const QString ch = spatial.channelDelayMs > 0.0 ? QStringLiteral("R") : QStringLiteral("L");
            parts.append(QStringLiteral("Time Align %1 +%2 ms")
                             .arg(ch)
                             .arg(std::abs(spatial.channelDelayMs), 0, 'f', 2));
        }
        if (spatial.loudnessCompensation && spatial.volumeAttenuationDb > 0.1) {
            parts.append(
                QStringLiteral("ISO 226 Loudness (−%1 dB)").arg(spatial.volumeAttenuationDb, 0, 'f', 1));
        }
        if (spatial.subsonicFilter) {
            parts.append(QStringLiteral("Subsonic 20 Hz HPF"));
        }
        if (std::abs(spatial.tiltDb) >= 0.05) {
            const QString sign = spatial.tiltDb > 0.0 ? QStringLiteral("+") : QStringLiteral("−");
            parts.append(
                QStringLiteral("Tilt EQ (%1%2 dB)").arg(sign).arg(std::abs(spatial.tiltDb), 0, 'f', 1));
        }
        if (std::abs(spatial.channelTrimDb) >= 0.05) {
            const QString ch = spatial.channelTrimDb > 0.0 ? QStringLiteral("L") : QStringLiteral("R");
            parts.append(QStringLiteral("L/R Trim (%1 −%2 dB)")
                             .arg(ch)
                             .arg(std::abs(spatial.channelTrimDb), 0, 'f', 1));
        }
        if (spatial.cdDeEmphasis) {
            parts.append(QStringLiteral("CD De-Emphasis (50/15 µs)"));
        }
        if (std::abs(spatial.stereoWidth - 1.0) > 0.005) {
            parts.append(QStringLiteral("Stereo Width %1%")
                             .arg(static_cast<int>(std::llround(spatial.stereoWidth * 100.0))));
        }
        if (spatial.swapChannels) {
            parts.append(QStringLiteral("L↔R Swap"));
        }
        if (spatial.mono) {
            parts.append(QStringLiteral("Mono"));
        } else {
            switch (spatial.crossfeed) {
            case audio::CrossfeedPreset::Default:
                parts.append(QStringLiteral("bs2b Default (700 Hz / 4.5 dB)"));
                break;
            case audio::CrossfeedPreset::ChuMoy:
                parts.append(QStringLiteral("bs2b Chu Moy (700 Hz / 6.0 dB)"));
                break;
            case audio::CrossfeedPreset::JanMeier:
                parts.append(QStringLiteral("bs2b Jan Meier (650 Hz / 9.5 dB)"));
                break;
            case audio::CrossfeedPreset::Off:
                break;
            }
        }
        if (std::abs(spatial.balance) > 0.01) {
            const int pct = static_cast<int>(std::llround(std::abs(spatial.balance) * 100.0));
            parts.append(QStringLiteral("Balance %1% %2")
                             .arg(pct)
                             .arg(spatial.balance < 0 ? QStringLiteral("L") : QStringLiteral("R")));
        }
        addNode("crossfeed", parts.join(QStringLiteral(" · ")), true);
    }
    const bool dsdActive = exclusive && dsdRate != audio::DsdRate::Off;
    const bool upsampleActive = !dsdActive && sourceRate > 0 && outputRate > 0 && outputRate != sourceRate;
    if (upsampleActive) {
        addNode("resample",
                QStringLiteral("soxr VHQ · %1 → %2 kHz")
                    .arg(sourceRate / 1000.0, 0, 'g', 4)
                    .arg(outputRate / 1000.0, 0, 'g', 4),
                true);
    }
    if (rgActive || hitsoundActive || speedActive || pitchActive || eqActive || convolverActive ||
        spatialActive || upsampleActive) {
        addNode("limiter",
                QStringLiteral("8× True-Peak · −%1 dBTP").arg(std::abs(limiterCeilingDb), 0, 'f', 1), true);
    }
    if (dsdActive) {
        const QString dsdLabel =
            dsdRate == audio::DsdRate::Dsd128
                ? QStringLiteral("5th-order 64-bit ΣΔ · DSD128 (5.64 MHz · 352.8 kHz DoP)")
                : QStringLiteral("5th-order 64-bit ΣΔ · DSD64 (2.82 MHz · 176.4 kHz DoP)");
        addNode("dsd", dsdLabel, true);
    } else if (ditherMode != audio::DitherMode::Off) {
        const int bits = ditherBits == 16 || ditherBits == 24
                             ? ditherBits
                             : (deviceType == audio::DeviceSampleType::Int16 ? 16 : 24);
        const QString dName = ditherMode == audio::DitherMode::Shaped ? QStringLiteral("Noise-Shaped TPDF")
                                                                      : QStringLiteral("TPDF");
        addNode("dither", QStringLiteral("%1 · %2 bit").arg(dName).arg(bits), true);
    }
    if (gain < 0.9999) {
        const QString vol = gain <= 0.0 ? QStringLiteral("−∞ dB")
                                        : QStringLiteral("%1 dB").arg(20.0 * std::log10(gain), 0, 'f', 1);
        addNode("volume", vol, true);
    }
    const QString mode = exclusive ? QStringLiteral("WASAPI Exclusive") : QStringLiteral("WASAPI Shared");
    const QString outDetail =
        deviceName.isEmpty()
            ? mode + QStringLiteral(" · ") + sampleTypeName(deviceType)
            : mode + QStringLiteral(" · ") + sampleTypeName(deviceType) + QStringLiteral(" · ") + deviceName;
    addNode("output", outDetail, !exclusive);
    if (!secondaryDeviceName.isEmpty()) {
        QString mirrorDetail = QStringLiteral("WASAPI Shared (Mirrored) · ") + secondaryDeviceName;
        if (secondaryDelayMs != 0) {
            const QString sign = secondaryDelayMs > 0 ? QStringLiteral("+") : QStringLiteral("−");
            mirrorDetail += QStringLiteral(" · %1%2 ms").arg(sign).arg(std::abs(secondaryDelayMs));
        }
        addNode("dualoutput", mirrorDetail, true);
    }
    return nodes;
}

audio::DitherMode toDitherMode(const QString& name) {
    if (name == QStringLiteral("tpdf")) {
        return audio::DitherMode::Tpdf;
    }
    if (name == QStringLiteral("shaped")) {
        return audio::DitherMode::Shaped;
    }
    return audio::DitherMode::Off;
}

audio::RepeatMode toRepeat(int mode) {
    return mode == 1 ? audio::RepeatMode::All : mode == 2 ? audio::RepeatMode::One : audio::RepeatMode::Off;
}

std::uint64_t freshSeed() {
    return (static_cast<std::uint64_t>(std::random_device{}()) << 32) ^ std::random_device{}();
}

} // namespace

/// Owns the Player on the playback thread. Every method runs there.
///
/// The queue is a list of entries (the songs as the user picked them); a PlayOrder decides the
/// sequence. The next kGaplessAhead songs of that sequence sit in the Player's own queue so they
/// join without a gap; `m_entries` maps each Player track back to its entry.
class PlaybackEngine : public QObject {
public:
    struct QueueItem {
        QString path;
        double cueStart = 0.0;
        double cueEnd = -1.0;
        QString album;
        double bpm = 0.0;
        double duration = 0.0;

        [[nodiscard]] bool isCueSegment() const noexcept { return cueStart > 0.0 || cueEnd >= 0.0; }
    };

    explicit PlaybackEngine(PlaybackController* controller)
        : m_controller(controller) {}

    /// First call on the playback thread: everything with thread affinity is made here.
    void start(double gain, double speed, double pitchSemitones, bool preservePitch,
               const QString& stretchAlgorithm, const audio::EqSettings& eqSettings,
               const audio::ConvolverSettings& convolverSettings,
               const audio::SpatialSettings& spatialSettings, bool spectrumEnabled, bool shuffle, int repeat,
               bool exclusive, int bufferMs, int targetSampleRate, const QString& dsdMode,
               const QString& ditherMode, int ditherBits, double crossfadeSeconds, bool smartCrossfade,
               const QString& deviceId, const QString& replayGainMode) {
        m_timer = new QTimer(this);
        m_timer->setInterval(kTickMs);
        QObject::connect(m_timer, &QTimer::timeout, this, [this] { tick(); });
        audio::PlayerOptions options;
        options.mode = exclusive ? audio::ShareMode::Exclusive : audio::ShareMode::Shared;
        options.deviceId = deviceId.toStdString();
        options.bufferMilliseconds = std::clamp(bufferMs, 15, 250);
        options.targetSampleRate = targetSampleRate;
        m_dsdRate = toDsdRate(dsdMode);
        options.dsdOutputMode = m_dsdRate;
        m_player = std::make_unique<audio::Player>(audio::AudioOutput::createDefault(), options);
        m_gain = gain;
        m_speed = speed;
        m_pitchSemitones = pitchSemitones;
        m_preservePitch = preservePitch;
        m_stretchAlgorithm = stretchAlgorithm;
        m_eqSettings = eqSettings;
        m_convolverSettings = convolverSettings;
        m_spatialSettings = spatialSettings;
        m_spectrumEnabled = spectrumEnabled;
        m_exclusive = exclusive;
        m_ditherMode = toDitherMode(ditherMode);
        m_ditherBits = ditherBits;
        m_crossfadeSeconds = crossfadeSeconds;
        m_smartCrossfade = smartCrossfade;
        m_deviceId = deviceId;
        m_replayGainMode = replayGainMode;
        m_player->setVolume(gain);
        m_player->setSpeedMode(preservePitch ? audio::SpeedMode::PreservePitch : audio::SpeedMode::Nightcore);
        m_player->setStretchAlgorithm(toStretchAlgorithm(stretchAlgorithm));
        m_player->setSpeed(speed);
        m_player->setPitchSemitones(pitchSemitones);
        m_player->setEqualizer(eqSettings);
        m_player->setConvolver(convolverSettings);
        m_player->setSpatial(spatialSettings);
        m_player->setHitsoundEnabled(m_hitsoundEnabled);
        m_player->setHitsoundGain(m_hitsoundGain);
        m_player->setHitsoundUseCustomSamples(m_hitsoundUseCustom);
        m_player->setHitsoundBank(m_hitsoundEvents, m_hitsoundSamples);
        m_player->setDither(m_ditherMode, m_ditherBits);
        m_player->setCrossfadeSeconds(m_crossfadeSeconds);
        m_player->setSilenceSkipMode(m_silenceSkipMode);
        m_player->setSilent(g_silentOutput);
        m_shuffle = shuffle;
        m_repeat = toRepeat(repeat);
    }

    void shutdown() {
        if (m_rgCancel) {
            m_rgCancel->store(true, std::memory_order_relaxed);
        }
        delete m_timer;
        m_timer = nullptr;
        m_player.reset(); // fades out and closes the device
    }

    void playQueue(std::vector<QueueItem> items, int start, int generation) {
        if (m_controller != nullptr && generation < m_controller->latestGeneration()) {
            return; // Superseded by a newer skip/selection before opening audio.
        }
        m_items = std::move(items);
        m_generation = generation;
        m_order.reset(static_cast<int>(m_items.size()));
        m_order.setRepeat(m_externalOnlineQueue ? audio::RepeatMode::Off : m_repeat);
        if (m_shuffle) {
            m_order.setShuffle(true, start, freshSeed());
        }
        playEntry(start);
    }

    /// Loads a queue paused at `position` (used to restore the previous session on startup).
    void prepareQueue(std::vector<QueueItem> items, int start, double position, int generation) {
        if (m_controller != nullptr && generation < m_controller->latestGeneration()) {
            return; // Superseded by a newer skip/selection before opening audio.
        }
        m_items = std::move(items);
        m_generation = generation;
        m_order.reset(static_cast<int>(m_items.size()));
        m_order.setRepeat(m_externalOnlineQueue ? audio::RepeatMode::Off : m_repeat);
        if (m_shuffle) {
            m_order.setShuffle(true, start, freshSeed());
        }
        m_error.clear();
        m_finishedTicks = 0;
        if (start < 0 || start >= static_cast<int>(m_items.size())) {
            return;
        }
        applyReplayGainFor(start);
        if (auto opened = m_player->open(pathOf(start)); !opened) {
            return;
        }
        m_entries = {start};
        topUp();
        const QueueItem& item = m_items[static_cast<std::size_t>(start)];
        const double targetPos = item.cueStart + std::max(0.0, position);
        const double limitPos = item.cueEnd > item.cueStart ? item.cueEnd : m_player->durationSeconds();
        if (targetPos > 0.5 && targetPos + 1.0 < limitPos) {
            m_player->seek(targetPos);
        } else if (item.cueStart > 0.01) {
            m_player->seek(item.cueStart);
        }
        m_playing = false;
        m_timer->stop();
        publish();
    }

    /// Plays queue entry `entry` now; the order carries on from there.
    /// When `skipUnreadable` is false (explicit user selection), never silently jump to another
    /// track if the chosen file cannot be opened.
    void playEntry(int entry, bool skipUnreadable = false) {
        m_error.clear();
        m_finishedTicks = 0;
        m_stallRecoveries = 0;
        m_lastHealthyPos = -1.0;
        if (m_player) {
            m_player->setShareMode(m_exclusive ? audio::ShareMode::Exclusive : audio::ShareMode::Shared);
        }
        std::optional<int> candidate = entry;
        const std::size_t maxTries = skipUnreadable ? m_items.size() : 1u;
        for (std::size_t tries = 0; candidate && tries < maxTries; ++tries) {
            applyReplayGainFor(*candidate);
            if (auto opened = m_player->open(pathOf(*candidate)); !opened) {
                m_error = QString::fromStdString(opened.error().message);
                if (!skipUnreadable) {
                    break;
                }
                candidate = m_order.next(*candidate); // unreadable during auto-advance: move on
                continue;
            }
            const QueueItem& item = m_items[static_cast<std::size_t>(*candidate)];
            if (item.cueStart > 0.01) {
                m_player->seek(item.cueStart);
            }
            m_entries = {*candidate};
            topUp();
            if (auto playing = m_player->play(); !playing) {
                m_error = QString::fromStdString(playing.error().message);
                break;
            }
            m_playing = true;
            m_timer->start();
            publish();
            return;
        }
        if (entry >= 0 && entry < static_cast<int>(m_items.size())) {
            // Preserve the failed queue position so Next/Previous can still navigate away cleanly.
            m_entries = {entry};
        } else {
            m_entries.clear();
        }
        m_playing = false;
        m_timer->stop();
        publish();
    }

    void togglePlay() {
        if (m_entries.empty()) {
            return;
        }
        if (m_playing) {
            m_player->pause();
            m_playing = false;
            m_timer->stop();
        } else if (m_player->play()) {
            m_playing = true;
            m_timer->start();
        }
        publish();
    }

    void stopAndClear() {
        m_player->stop();
        m_timer->stop();
        m_items.clear();
        m_entries.clear();
        m_playing = false;
        m_error.clear();
        m_finishedTicks = 0;
        m_queueEndedPending = false;
        ++m_generation;
        publish();
    }

    void next() {
        if (const auto at = current()) {
            if (const auto following = m_order.next(*at)) {
                playEntry(*following, true);
            }
        }
    }

    void drainPendingSteps() {
        if (m_controller == nullptr) {
            return;
        }
        const int delta = m_controller->takePendingLocalSteps();
        if (delta == 0) {
            return;
        }
        const auto at = current();
        if (!at) {
            return;
        }
        if (delta == -1) {
            previous();
            return;
        }
        int cur = *at;
        const int steps = std::abs(delta);
        bool moved = false;
        for (int i = 0; i < steps; ++i) {
            const auto nextIdx = delta > 0 ? m_order.next(cur) : m_order.previous(cur);
            if (!nextIdx) {
                break;
            }
            cur = *nextIdx;
            moved = true;
        }
        if (moved) {
            playEntry(cur, true);
        } else if (delta < 0) {
            const double cueStart = m_items[static_cast<std::size_t>(*at)].cueStart;
            m_player->seek(cueStart);
            publish();
        }
    }

    void previous() {
        const auto at = current();
        if (!at) {
            return;
        }
        const double cueStart = m_items[static_cast<std::size_t>(*at)].cueStart;
        const double localPos = std::max(0.0, m_player->positionSeconds() - cueStart);
        // Like every player: a few seconds in, "previous" means "from the top".
        const auto before = m_order.previous(*at);
        if (localPos > 3.0 || !before) {
            m_player->seek(cueStart);
            publish();
        } else {
            playEntry(*before, true);
        }
    }

    void seek(double seconds, int generation, std::uint64_t seekSeq) {
        if (generation != m_generation) {
            return; // Ignore seeks targeting a replaced queue / previous track load.
        }
        m_appliedSeekSeq = std::max(m_appliedSeekSeq, seekSeq);
        if (const auto at = current()) {
            const QueueItem& item = m_items[static_cast<std::size_t>(*at)];
            double localSec = std::max(0.0, seconds);
            if (item.cueEnd > item.cueStart + 0.05) {
                localSec = std::min(localSec, (item.cueEnd - item.cueStart) - 0.05);
            }
            m_player->seek(item.cueStart + localSec);
            publish();
        }
    }

    void setShuffle(bool shuffle, std::uint64_t seed) {
        m_shuffle = shuffle;
        if (const auto at = current()) {
            m_order.setShuffle(shuffle, *at, seed);
            refreshUpcoming();
        }
        publish();
    }

    void setRepeat(int mode) {
        m_repeat = toRepeat(mode);
        m_order.setRepeat(m_externalOnlineQueue ? audio::RepeatMode::Off : m_repeat);
        refreshUpcoming();
        publish();
    }

    void setExternalOnlineQueue(bool active) {
        if (m_externalOnlineQueue == active) {
            return;
        }
        m_externalOnlineQueue = active;
        m_order.setRepeat(m_externalOnlineQueue ? audio::RepeatMode::Off : m_repeat);
        refreshUpcoming();
    }

    void setGain(double gain) {
        m_gain = gain;
        if (m_player) {
            m_player->setVolume(gain);
            publish();
        }
    }

    void setSpeed(double speed) {
        m_speed = speed;
        if (m_player) {
            m_player->setSpeed(speed);
            publish();
        }
    }

    void setPitchSemitones(double semitones) {
        m_pitchSemitones = semitones;
        if (m_player) {
            m_player->setPitchSemitones(semitones);
            publish();
        }
    }

    void setPreservePitch(bool preserve) {
        m_preservePitch = preserve;
        if (m_player) {
            m_player->setSpeedMode(preserve ? audio::SpeedMode::PreservePitch : audio::SpeedMode::Nightcore);
            publish();
        }
    }

    void setStretchAlgorithm(const QString& algorithm) {
        m_stretchAlgorithm = algorithm;
        if (m_player) {
            m_player->setStretchAlgorithm(toStretchAlgorithm(algorithm));
            publish();
        }
    }

    void setEqualizer(const audio::EqSettings& settings) {
        m_eqSettings = settings;
        if (m_player) {
            m_player->setEqualizer(settings);
            publish();
        }
    }

    void reopenCurrentTrack() {
        if (const auto at = current()) {
            const double pos = m_player->positionSeconds();
            const bool wasPlaying = m_playing;
            m_error.clear();
            if (auto opened = m_player->open(pathOf(*at)); !opened) {
                m_error = QString::fromStdString(opened.error().message);
                m_playing = false;
                m_timer->stop();
                publish();
                return;
            }
            m_entries = {*at};
            topUp();
            if (pos > 0.05) {
                m_player->seek(pos);
            }
            if (wasPlaying) {
                if (auto playing = m_player->play(); !playing) {
                    m_error = QString::fromStdString(playing.error().message);
                    m_playing = false;
                    m_timer->stop();
                } else {
                    m_playing = true;
                    m_timer->start();
                }
            }
            publish();
        }
    }

    void setExclusiveMode(bool exclusive) {
        m_exclusive = exclusive;
        if (!m_player) {
            return;
        }
        m_player->setShareMode(exclusive ? audio::ShareMode::Exclusive : audio::ShareMode::Shared);
        reopenCurrentTrack();
    }

    void setBufferMilliseconds(int ms) {
        if (!m_player) {
            return;
        }
        m_player->setBufferMilliseconds(ms);
        reopenCurrentTrack();
    }

    void setTargetSampleRate(int rate) {
        if (!m_player) {
            return;
        }
        m_player->setTargetSampleRate(rate);
        reopenCurrentTrack();
    }

    void setDsdMode(const QString& mode) {
        m_dsdRate = toDsdRate(mode);
        if (!m_player) {
            return;
        }
        m_player->setDsdOutputMode(m_dsdRate);
        reopenCurrentTrack();
    }

    void setDither(const QString& mode, int bits) {
        m_ditherMode = toDitherMode(mode);
        m_ditherBits = bits;
        if (m_player) {
            m_player->setDither(m_ditherMode, m_ditherBits);
        }
        publish();
    }

    void setCrossfadeSeconds(double seconds) {
        m_crossfadeSeconds = std::clamp(seconds, 0.0, 8.0);
        updateEffectiveCrossfade();
        publish();
    }

    void setSmartCrossfade(bool enabled) {
        m_smartCrossfade = enabled;
        updateEffectiveCrossfade();
        publish();
    }

    void updateEffectiveCrossfade() {
        double eff = m_crossfadeSeconds;
        if (m_smartCrossfade) {
            if (const auto at = current(); at) {
                const QueueItem& cur = m_items[static_cast<std::size_t>(*at)];
                if (const auto nxt = m_order.after(*at); nxt) {
                    const QueueItem& nextItem = m_items[static_cast<std::size_t>(*nxt)];
                    const bool sameAlbum = !cur.album.trimmed().isEmpty() &&
                                           cur.album.compare(nextItem.album, Qt::CaseInsensitive) == 0;
                    eff = audio::computeSmartCrossfadeSeconds(cur.bpm, nextItem.bpm, cur.duration,
                                                              nextItem.duration, sameAlbum);
                } else {
                    eff = 0.0;
                }
            } else {
                eff = 0.0;
            }
        }
        m_effectiveCrossfadeSeconds = eff;
        if (m_player) {
            m_player->setCrossfadeSeconds(eff);
        }
    }

    void setConvolver(const audio::ConvolverSettings& settings) {
        m_convolverSettings = settings;
        if (m_player) {
            m_player->setConvolver(settings);
        }
        publish();
    }

    void setHitsoundEnabled(bool enabled) {
        m_hitsoundEnabled = enabled;
        if (m_player) {
            m_player->setHitsoundEnabled(enabled);
        }
        publish();
    }

    void setSilenceSkipMode(audio::SilenceSkipMode mode) {
        m_silenceSkipMode = mode;
        if (m_player) {
            m_player->setSilenceSkipMode(mode);
        }
        publish();
    }

    void setHitsoundGain(double gain) {
        m_hitsoundGain = std::clamp(gain, 0.05, 1.0);
        if (m_player) {
            m_player->setHitsoundGain(m_hitsoundGain);
        }
        publish();
    }

    void setHitsoundUseCustomSamples(bool use) {
        m_hitsoundUseCustom = use;
        if (m_player) {
            m_player->setHitsoundUseCustomSamples(use);
        }
        publish();
    }

    void setHitsoundBank(std::vector<audio::HitsoundSynth::Event> events,
                         std::vector<audio::HitsoundSynth::SampleBuffer> samples) {
        m_hitsoundEvents = std::move(events);
        m_hitsoundSamples = std::move(samples);
        if (m_player) {
            m_player->setHitsoundBank(m_hitsoundEvents, m_hitsoundSamples);
        }
        publish();
    }

    void setHttpProxyUrl(const QString& proxyUrl) {
        if (m_player) {
            m_player->setHttpProxyUrl(proxyUrl.trimmed().toStdString());
        }
    }

    void setStreamConfig(const QString& proxyUrl, std::vector<std::pair<std::string, std::string>> headers,
                         bool isLiveHint, std::shared_ptr<std::atomic_bool> cancelFlag) {
        if (m_player) {
            m_player->setHttpProxyUrl(proxyUrl.trimmed().toStdString());
            m_player->setStreamHeaders(std::move(headers));
            m_player->setStreamLiveHint(isLiveHint);
            m_player->setOpenCancelFlag(std::move(cancelFlag));
        }
    }

    void setOutputDeviceId(const QString& deviceId) {
        m_deviceId = deviceId;
        if (!m_player) {
            return;
        }
        m_player->setOutputDeviceId(deviceId.toStdString());
        reopenCurrentTrack();
    }

    void setDualOutput(const QString& secondaryDeviceId, double secondaryGain, int secondaryDelayMs,
                       bool reopen = true) {
        m_secondaryDeviceId = secondaryDeviceId;
        m_secondaryGain = std::clamp(secondaryGain, 0.0, 1.0);
        m_secondaryDelayMs = std::clamp(secondaryDelayMs, -50, 300);
        if (!m_player) {
            return;
        }
        m_player->setSecondaryDeviceId(m_secondaryDeviceId.toStdString());
        m_player->setSecondaryVolume(m_secondaryGain);
        m_player->setSecondaryDelayMs(m_secondaryDelayMs);
        if (reopen) {
            reopenCurrentTrack();
        }
    }

    void setSecondaryVolume(double secondaryGain) {
        m_secondaryGain = std::clamp(secondaryGain, 0.0, 1.0);
        if (m_player) {
            m_player->setSecondaryVolume(m_secondaryGain);
        }
    }

    void setSecondaryDelayMs(int secondaryDelayMs) {
        m_secondaryDelayMs = std::clamp(secondaryDelayMs, -50, 300);
        if (m_player) {
            m_player->setSecondaryDelayMs(m_secondaryDelayMs);
        }
        publish();
    }

    void setReplayGainMode(const QString& mode) {
        m_replayGainMode = mode;
        if (const auto at = current()) {
            applyReplayGainFor(*at);
        } else if (m_player) {
            m_replayGainDb = 0.0;
            m_player->setReplayGainDb(0.0);
        }
        publish();
    }

    void setReplayGainTargetLufs(double lufs) {
        m_replayGainTargetLufs = std::clamp(lufs, -23.0, -14.0);
        if (const auto at = current()) {
            applyReplayGainFor(*at);
        }
        publish();
    }

    void setLimiterCeilingDb(double ceilingDb) {
        m_limiterCeilingDb = std::clamp(ceilingDb, -6.0, -0.05);
        if (m_player) {
            m_player->setLimiterCeilingDb(m_limiterCeilingDb);
        }
        publish();
    }

    void setSpatial(const audio::SpatialSettings& settings) {
        m_spatialSettings = settings;
        if (m_player) {
            m_player->setSpatial(settings);
        }
        publish();
    }

    void setSpectrumEnabled(bool enabled) {
        m_spectrumEnabled = enabled;
        if (!enabled) {
            m_spectrum.reset();
        }
        publish();
    }

    void pausePlayback() {
        if (m_playing && m_player) {
            m_player->pause();
            m_playing = false;
            m_timer->stop();
            m_spectrum.reset();
            publish();
        }
    }

    void appendTrack(QueueItem item) {
        m_items.push_back(std::move(item));
        m_order.append();
        refreshUpcoming();
        publish();
    }

    void appendTracks(std::vector<QueueItem> items) {
        if (items.empty()) {
            return;
        }
        m_items.reserve(m_items.size() + items.size());
        for (QueueItem& item : items) {
            m_items.push_back(std::move(item));
            m_order.append();
        }
        refreshUpcoming();
        publish();
    }

    void insertNextTrack(QueueItem item) {
        m_items.push_back(std::move(item));
        if (const auto at = current()) {
            m_order.insertAfter(*at);
        } else {
            m_order.append();
        }
        refreshUpcoming();
        publish();
    }

    void removeEntry(int entry) {
        if (const auto at = current(); at && *at == entry) {
            return;
        }
        if (!m_order.remove(entry)) {
            return;
        }
        refreshUpcoming();
        publish();
    }

    void moveEntry(int entry, int delta) {
        const auto at = current();
        if (!m_order.move(entry, delta, at.value_or(-1))) {
            return;
        }
        refreshUpcoming();
        publish();
    }

    void sortUpcomingByBpm(bool descending) {
        const auto at = current();
        if (!at) {
            return;
        }
        std::vector<int> tail = m_order.entriesAfter(*at);
        if (tail.size() <= 1) {
            return;
        }
        std::stable_sort(tail.begin(), tail.end(), [this, descending](int a, int b) {
            const double ba = (a >= 0 && static_cast<std::size_t>(a) < m_items.size())
                                  ? m_items[static_cast<std::size_t>(a)].bpm
                                  : 0.0;
            const double bb = (b >= 0 && static_cast<std::size_t>(b) < m_items.size())
                                  ? m_items[static_cast<std::size_t>(b)].bpm
                                  : 0.0;
            const bool aHas = ba > 0.5;
            const bool bHas = bb > 0.5;
            if (aHas != bHas) {
                return aHas; // Known BPM tracks always precede 0-BPM tracks.
            }
            return descending ? (ba > bb) : (ba < bb);
        });
        if (!m_order.reorderAfter(*at, tail)) {
            return;
        }
        refreshUpcoming();
        publish();
    }

    void shuffleUpcoming() {
        const auto at = current();
        if (!at || !m_order.shuffleAfter(*at, freshSeed())) {
            return;
        }
        refreshUpcoming();
        publish();
    }

    void reverseUpcoming() {
        const auto at = current();
        if (!at || !m_order.reverseAfter(*at)) {
            return;
        }
        refreshUpcoming();
        publish();
    }

    void spreadUpcomingArtists(const std::vector<std::string>& artistByEntry) {
        const auto at = current();
        if (!at) {
            return;
        }
        const std::vector<int> tail = m_order.entriesAfter(*at);
        if (tail.size() <= 1) {
            return;
        }
        std::vector<std::string> keys;
        keys.reserve(tail.size());
        for (int entry : tail) {
            if (entry >= 0 && static_cast<std::size_t>(entry) < artistByEntry.size()) {
                keys.push_back(artistByEntry[static_cast<std::size_t>(entry)]);
            } else {
                keys.emplace_back();
            }
        }
        std::string currentKey;
        if (*at >= 0 && static_cast<std::size_t>(*at) < artistByEntry.size()) {
            currentKey = artistByEntry[static_cast<std::size_t>(*at)];
        }
        const std::vector<int> spread = audio::interleaveByGroup(tail, keys, currentKey);
        if (!m_order.reorderAfter(*at, spread)) {
            return;
        }
        refreshUpcoming();
        publish();
    }

    void clearUpcoming() {
        const auto at = current();
        if (!at || !m_order.trimAfter(*at)) {
            return;
        }
        refreshUpcoming();
        publish();
    }

    void deduplicateUpcoming() {
        const auto at = current();
        if (!at) {
            return;
        }
        auto keyOf = [this](int entry) -> QString {
            if (entry < 0 || static_cast<std::size_t>(entry) >= m_items.size()) {
                return {};
            }
            const QueueItem& q = m_items[static_cast<std::size_t>(entry)];
            QString k = QDir::fromNativeSeparators(q.path).trimmed().toCaseFolded();
            if (q.isCueSegment()) {
                k += QStringLiteral("#%1:%2").arg(q.cueStart, 0, 'f', 2).arg(q.cueEnd, 0, 'f', 2);
            }
            return k;
        };
        QSet<QString> seen;
        const QString curKey = keyOf(*at);
        if (!curKey.isEmpty()) {
            seen.insert(curKey);
        }
        bool changed = false;
        for (int entry : m_order.entriesAfter(*at)) {
            const QString k = keyOf(entry);
            if (!k.isEmpty() && seen.contains(k)) {
                changed |= m_order.remove(entry);
            } else if (!k.isEmpty()) {
                seen.insert(k);
            }
        }
        if (changed) {
            refreshUpcoming();
            publish();
        }
    }

private:
    [[nodiscard]] std::optional<int> current() const {
        const int track = m_entries.empty() ? -1 : m_player->currentTrack();
        if (track < 0 || track >= static_cast<int>(m_entries.size())) {
            return std::nullopt;
        }
        return m_entries[static_cast<std::size_t>(track)];
    }

    [[nodiscard]] std::filesystem::path pathOf(int entry) const {
        return std::filesystem::path(m_items[static_cast<std::size_t>(entry)].path.toStdWString());
    }

    /// Keeps the Player's own queue at least half full with the songs that come next.
    /// CUE virtual tracks stop at `cueEnd` via tick(), so we do not gaplessly queue past one.
    void topUp() {
        const int heard = std::max(0, m_player->currentTrack());
        const int queued = static_cast<int>(m_entries.size()) - 1 - heard;
        if (m_entries.empty() || queued >= kGaplessAhead / 2) {
            return;
        }
        if (m_items[static_cast<std::size_t>(m_entries.back())].isCueSegment()) {
            return;
        }
        for (const int entry : m_order.upcoming(m_entries.back(), kGaplessAhead - queued)) {
            if (m_items[static_cast<std::size_t>(entry)].isCueSegment()) {
                break; // Next track is a CUE slice: open cleanly at its cueStart when this track ends.
            }
            m_player->enqueue(pathOf(entry));
            m_entries.push_back(entry);
        }
        updateEffectiveCrossfade();
    }

    /// Shuffle or repeat changed: swap the Player's not-yet-started tracks for the new sequence.
    void refreshUpcoming() {
        if (m_entries.empty()) {
            return;
        }
        // The processing thread may claim one more track between the two calls: then retry.
        for (int attempt = 0; attempt < 8; ++attempt) {
            const int keep = std::clamp(m_player->claimedTracks(), 1, static_cast<int>(m_entries.size()));
            const int anchorEntry = m_entries[static_cast<std::size_t>(keep - 1)];
            std::vector<int> upcoming;
            std::vector<std::filesystem::path> paths;
            if (!m_items[static_cast<std::size_t>(anchorEntry)].isCueSegment()) {
                auto nextList = m_order.upcoming(anchorEntry, kGaplessAhead);
                if (nextList.empty() && keep > 1) {
                    if (const auto curEntry = current()) {
                        nextList = m_order.upcoming(*curEntry, kGaplessAhead);
                    }
                }
                for (const int entry : nextList) {
                    if (m_items[static_cast<std::size_t>(entry)].isCueSegment()) {
                        break;
                    }
                    upcoming.push_back(entry);
                    paths.push_back(pathOf(entry));
                }
            }
            if (m_player->replaceUpcoming(keep, paths)) {
                m_entries.resize(static_cast<std::size_t>(keep));
                m_entries.insert(m_entries.end(), upcoming.begin(), upcoming.end());
                updateEffectiveCrossfade();
                return;
            }
        }
    }

    void applyReplayGainFor(int entry) {
        m_rgAppliedEntry = entry;
        ++m_rgGeneration;
        if (m_rgCancel) {
            m_rgCancel->store(true, std::memory_order_relaxed);
        }
        if (!m_player || m_replayGainMode == QStringLiteral("off") || entry < 0 ||
            entry >= static_cast<int>(m_items.size())) {
            m_replayGainDb = 0.0;
            if (m_player) {
                m_player->setReplayGainDb(0.0);
            }
            return;
        }
        const QString qPath = m_items[static_cast<std::size_t>(entry)].path;
        if (qPath.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
            qPath.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
            m_replayGainDb = 0.0;
            m_player->setReplayGainDb(0.0);
            return;
        }
        const std::filesystem::path fsPath = pathOf(entry);
        const audio::ReplayGainInfo rg = audio::readReplayGain(fsPath);
        const QString albumName = m_items[static_cast<std::size_t>(entry)].album.trimmed();
        std::optional<double> gain;
        if (m_replayGainMode == QStringLiteral("album")) {
            if (rg.albumGainDb) {
                gain = rg.albumGainDb;
            } else if (!albumName.isEmpty()) {
                // Prefer cached true BS.1770-4 cross-track album integrated loudness before track fallback.
                const std::string albumKey = albumName.toLower().toUtf8().toStdString();
                if (auto db = library::LibraryDatabase::open(libraryDbPath())) {
                    if (auto albumCached = db->loadAlbumLoudness(albumKey)) {
                        gain = albumCached->gainDb;
                    }
                }
            }
            if (!gain) {
                gain = rg.trackGainDb;
            }
        } else {
            gain = rg.trackGainDb ? rg.trackGainDb : rg.albumGainDb;
        }
        const double targetOffsetDb = m_replayGainTargetLufs - (-18.0);
        if (gain) {
            m_replayGainDb = std::clamp(*gain + targetOffsetDb, -24.0, 18.0);
            m_player->setReplayGainDb(m_replayGainDb);
            return;
        }

        // Fall back to EBU R128 loudness cached in library.db; if absent, analyze on a background
        // worker and apply smoothly once ready.
        const std::string normKey = normalizePathKey(qPath);
        const QFileInfo fi(qPath);
        const std::int64_t mtime = fi.exists() ? fi.lastModified().toSecsSinceEpoch() : 0;
        const std::int64_t size = fi.exists() ? fi.size() : 0;
        if (auto db = library::LibraryDatabase::open(libraryDbPath())) {
            if (auto cached = db->loadLoudness(normKey);
                cached && cached->fileMtime == mtime && cached->fileSize == size) {
                m_replayGainDb = std::clamp(cached->gainDb + targetOffsetDb, -24.0, 18.0);
                m_player->setReplayGainDb(m_replayGainDb);
                return;
            }
        }

        m_replayGainDb = 0.0;
        m_player->setReplayGainDb(0.0);
        auto cancel = std::make_shared<std::atomic_bool>(false);
        m_rgCancel = cancel;
        const std::uint64_t gen = m_rgGeneration;
        const QPointer<PlaybackEngine> guard(this);
        QThreadPool::globalInstance()->start([guard, fsPath, normKey, mtime, size, entry, gen, cancel] {
            auto analyzed = audio::LoudnessAnalyzer::analyzeFile(fsPath, cancel.get());
            if (!analyzed || !analyzed->valid || cancel->load(std::memory_order_relaxed)) {
                return;
            }
            if (auto db = library::LibraryDatabase::open(libraryDbPath())) {
                (void)db->saveLoudness(normKey, library::LoudnessEntry{mtime, size, analyzed->replayGainDb,
                                                                       analyzed->samplePeak});
            }
            if (!guard) {
                return;
            }
            const double gainDb = analyzed->replayGainDb;
            QMetaObject::invokeMethod(
                guard.data(),
                [guard, entry, gen, gainDb] {
                    if (!guard || guard->m_rgGeneration != gen || guard->m_rgAppliedEntry != entry ||
                        !guard->m_player || guard->m_replayGainMode == QStringLiteral("off")) {
                        return;
                    }
                    const double effective =
                        std::clamp(gainDb + (guard->m_replayGainTargetLufs - (-18.0)), -24.0, 18.0);
                    guard->m_replayGainDb = effective;
                    guard->m_player->setReplayGainDb(effective);
                    guard->publish();
                },
                Qt::QueuedConnection);
        });
    }

    void tick() {
        if (m_entries.empty()) {
            return;
        }
        // Self-heal if WASAPI (especially Exclusive mode on Realtek/USB HDA drivers) silently stops
        // delivering buffer events or invalidates the endpoint mid-playback: automatically reopen
        // the stream so the user never gets stuck in silence needing a manual track switch.
        if (m_playing && m_player && m_player->outputStalled()) {
            if (m_stallRecoveries < 2) {
                ++m_stallRecoveries;
                const bool fallbackToShared = (m_stallRecoveries == 2 && m_exclusive);
                if (fallbackToShared) {
                    m_player->setShareMode(audio::ShareMode::Shared);
                }
                reopenCurrentTrack();
                if (fallbackToShared && m_player) {
                    // Keep the user's Exclusive preference for subsequent tracks.
                    m_player->setShareMode(audio::ShareMode::Exclusive);
                }
                return;
            }
        } else if (m_playing && m_player && m_stallRecoveries > 0) {
            const double curPos = m_player->positionSeconds();
            if (m_lastHealthyPos < 0.0) {
                m_lastHealthyPos = curPos;
            } else if (curPos > m_lastHealthyPos + 0.5) {
                m_stallRecoveries = 0;
                m_lastHealthyPos = curPos;
            }
        }
        if (const auto at = current(); at) {
            if (*at != m_rgAppliedEntry) {
                applyReplayGainFor(*at);
                updateEffectiveCrossfade();
            }
            const QueueItem& item = m_items[static_cast<std::size_t>(*at)];
            if (item.cueEnd > item.cueStart && m_player->positionSeconds() >= item.cueEnd - 0.04) {
                if (const auto following = m_order.after(*at)) {
                    playEntry(*following, true);
                    return;
                }
                m_player->stop();
                m_playing = false;
                m_queueEndedPending = true;
                m_timer->stop();
                publish();
                return;
            }
        }
        if (m_player->finished()) {
            // Give the device a few ticks to play out its buffer, then move on. The Player stops
            // early at a song in another format: that one is next, on a fresh device stream.
            if (++m_finishedTicks >= 3) {
                const int track = m_player->currentTrack();
                std::optional<int> following;
                if (track + 1 < static_cast<int>(m_entries.size())) {
                    following = m_entries[static_cast<std::size_t>(track + 1)];
                } else if (const auto at = current()) {
                    following = m_order.after(*at);
                }
                if (following) {
                    playEntry(*following, true);
                    return;
                }
                const auto lastEntry = current();
                m_player->stop();
                if (lastEntry) {
                    // Keep the finished track selected instead of resetting back to m_entries[0].
                    m_entries = {*lastEntry};
                }
                m_playing = false;
                m_queueEndedPending = true;
                m_timer->stop();
            }
        } else {
            m_finishedTicks = 0;
            topUp();
        }
        publish();
    }

    void publish() {
        PlaybackController::State state;
        state.generation = m_generation;
        state.seekSeq = m_appliedSeekSeq;
        state.queueEnded = m_queueEndedPending;
        m_queueEndedPending = false;
        if (const auto at = current()) {
            const audio::SourceFormat fmt = m_player->format();
            const QueueItem& item = m_items[static_cast<std::size_t>(*at)];
            const audio::ClockSnapshot clockSnap = m_player->clockSnapshot();
            const double rawPos = clockSnap.sourceSeconds;
            const double rawDur = m_player->durationSeconds();
            state.index = *at;
            state.position = std::max(0.0, rawPos - item.cueStart);
            const double effectiveDur =
                rawDur > 0.0 ? std::max(0.0, rawDur - item.cueStart) : std::max(0.0, item.duration);
            state.duration = item.cueEnd > item.cueStart ? (item.cueEnd - item.cueStart) : effectiveDur;
            if (m_error.isEmpty()) {
                const std::string decErr = m_player->lastDecodeError();
                if (!decErr.empty()) {
                    m_error = QString::fromStdString(decErr);
                }
            }
            state.clockHostSeconds = clockSnap.hostTimeSeconds;
            state.clockRate = clockSnap.rate;
            state.clockGeneration = clockSnap.generation;
            state.formatText = describe(fmt);
            state.liveStream = m_player->isLiveStream();
            state.liveStreamTitle = QString::fromStdString(m_player->liveStreamTitle());
            state.outputDevice = QString::fromStdString(m_player->deviceName());
            state.secondaryOutputDevice = QString::fromStdString(m_player->secondaryDeviceName());
            state.secondaryOutputError = QString::fromStdString(m_player->secondaryOutputError());
            const int srcRate = m_player->sourceSampleRate();
            const int outRate = m_player->outputSampleRate();
            const bool hdcdActive = m_player->hdcdDetected();
            const bool hitsoundActive = m_hitsoundEnabled && !m_hitsoundEvents.empty();
            const bool activeExclusive = m_player->activeShareMode() == audio::ShareMode::Exclusive;
            const bool dsdActive = activeExclusive && m_dsdRate != audio::DsdRate::Off;
            state.bitPerfect = activeExclusive && !dsdActive && !hdcdActive && !hitsoundActive &&
                               m_silenceSkipMode == audio::SilenceSkipMode::Off && m_speed == 1.0 &&
                               std::abs(m_pitchSemitones) <= 0.01 && outRate == srcRate &&
                               m_ditherMode == audio::DitherMode::Off && m_effectiveCrossfadeSeconds < 0.05 &&
                               !m_eqSettings.isActive() && !m_convolverSettings.isActive() &&
                               !m_spatialSettings.isActive() && std::abs(m_replayGainDb) <= 0.01 &&
                               m_gain >= 0.9999 && fmt.lossless && fmt.bitsPerSample > 0 &&
                               fmt.bitsPerSample <= 24;
            state.signalPath = buildSignalPath(
                state.formatText, hdcdActive, m_silenceSkipMode, hitsoundActive,
                m_hitsoundUseCustom && !m_hitsoundSamples.empty(), m_hitsoundGain, m_replayGainDb,
                m_replayGainMode, m_speed, m_pitchSemitones, m_preservePitch, m_stretchAlgorithm,
                m_eqSettings, m_convolverSettings, m_spatialSettings, srcRate, outRate, m_limiterCeilingDb,
                m_dsdRate, m_ditherMode, m_ditherBits, m_gain, activeExclusive, m_player->deviceSampleType(),
                state.outputDevice, state.secondaryOutputDevice, m_secondaryDelayMs);
            state.upNext = m_order.upcoming(*at, kUpNextShown);
        }
        if (m_spectrumEnabled) {
            if (m_playing && m_player) {
                std::array<float, audio::SpectrumAnalyzer::kFftSize> mono{};
                if (m_player->copyRecentMonoSamples(mono) == mono.size()) {
                    m_spectrum.analyze(mono, m_player->sampleRate());
                } else {
                    m_spectrum.decay();
                }
            } else {
                m_spectrum.reset();
            }
            const auto bands = m_spectrum.bands();
            state.spectrum.assign(bands.begin(), bands.end());
            const auto osc = m_spectrum.oscilloscope();
            state.oscilloscope.assign(osc.begin(), osc.end());
        }
        if (m_playing && m_player) {
            const auto lv = m_player->outputLevels();
            state.levelPeakL = lv.leftPeak;
            state.levelPeakR = lv.rightPeak;
            state.levelRmsL = lv.leftRms;
            state.levelRmsR = lv.rightRms;
            state.levelCorrelation = lv.correlation;
        }
        state.playing = m_playing;
        state.shuffle = m_shuffle;
        state.repeat = m_repeat == audio::RepeatMode::All ? 1 : m_repeat == audio::RepeatMode::One ? 2 : 0;
        state.error = m_error;
        QMetaObject::invokeMethod(
            m_controller, [c = m_controller, state] { c->apply(state); }, Qt::QueuedConnection);
    }

    PlaybackController* m_controller;
    std::unique_ptr<audio::Player> m_player;
    std::vector<QueueItem> m_items;
    audio::PlayOrder m_order;
    std::vector<int> m_entries; ///< Player track -> queue entry.
    QTimer* m_timer = nullptr;
    int m_generation = 0;
    std::uint64_t m_appliedSeekSeq = 0;
    double m_gain = 1.0;
    double m_speed = 1.0;
    double m_pitchSemitones = 0.0;
    bool m_preservePitch = false;
    QString m_stretchAlgorithm = QStringLiteral("rubberband");
    audio::EqSettings m_eqSettings;
    audio::ConvolverSettings m_convolverSettings;
    audio::SpatialSettings m_spatialSettings;
    bool m_hitsoundEnabled = false;
    bool m_hitsoundUseCustom = true;
    double m_hitsoundGain = 0.35;
    bool m_externalOnlineQueue = false;
    std::vector<audio::HitsoundSynth::Event> m_hitsoundEvents;
    std::vector<audio::HitsoundSynth::SampleBuffer> m_hitsoundSamples;
    audio::SpectrumAnalyzer m_spectrum{audio::SpectrumAnalyzer::kDefaultBands};
    bool m_spectrumEnabled = true;
    bool m_exclusive = false;
    audio::DsdRate m_dsdRate = audio::DsdRate::Off;
    audio::DitherMode m_ditherMode = audio::DitherMode::Off;
    int m_ditherBits = 0;
    double m_crossfadeSeconds = 0.0;
    bool m_smartCrossfade = false;
    double m_effectiveCrossfadeSeconds = 0.0;
    audio::SilenceSkipMode m_silenceSkipMode = audio::SilenceSkipMode::Off;
    QString m_deviceId;
    QString m_secondaryDeviceId;
    double m_secondaryGain = 1.0;
    int m_secondaryDelayMs = 0;
    QString m_replayGainMode = QStringLiteral("off");
    double m_replayGainTargetLufs = -18.0;
    double m_limiterCeilingDb = -1.0;
    double m_replayGainDb = 0.0;
    int m_rgAppliedEntry = -1;
    std::uint64_t m_rgGeneration = 0;
    std::shared_ptr<std::atomic_bool> m_rgCancel;
    bool m_playing = false;
    bool m_queueEndedPending = false;
    bool m_shuffle = false;
    audio::RepeatMode m_repeat = audio::RepeatMode::Off;
    int m_finishedTicks = 0;
    int m_stallRecoveries = 0;
    double m_lastHealthyPos = -1.0;
    QString m_error;
};

PlaybackController::PlaybackController(QObject* parent)
    : QObject(parent)
    , m_eqSettings(std::make_unique<audio::EqSettings>())
    , m_abxSession(std::make_unique<audio::AbxSession>())
    , m_clock(std::make_unique<audio::PlaybackClock>())
    , m_clockSmoother(std::make_unique<audio::ClockSmoother>())
    , m_tapTempo(std::make_unique<library::TapTempo>()) {
    {
        QSettings settings(settingsFile(), QSettings::IniFormat);
        m_volume = settings.value(QStringLiteral("playback/volume"), 0.8).toDouble();
        m_speed = normalizeSpeed(settings.value(QStringLiteral("playback/speed"), 1.0).toDouble());
        m_preservePitch = settings.value(QStringLiteral("playback/preservePitch"), false).toBool();
        m_rememberTrackSpeed = settings.value(QStringLiteral("playback/rememberTrackSpeed"), false).toBool();
        const QString algo =
            settings.value(QStringLiteral("playback/stretchAlgorithm"), QStringLiteral("rubberband"))
                .toString();
        m_stretchAlgorithm = algo == QStringLiteral("signalsmith") ? QStringLiteral("signalsmith")
                                                                   : QStringLiteral("rubberband");
        m_eqSettings->enabled = settings.value(QStringLiteral("dsp/eqEnabled"), false).toBool();
        m_eqSettings->preampDb =
            std::clamp(settings.value(QStringLiteral("dsp/eqPreamp"), 0.0).toDouble(), -12.0, 6.0);
        m_eqSettings->bands = deserializeEqBands(settings.value(QStringLiteral("dsp/eqBands")).toString());
        m_eqPreset = settings.value(QStringLiteral("dsp/eqPreset"), QStringLiteral("flat")).toString();
        m_state.shuffle = settings.value(QStringLiteral("playback/shuffle"), false).toBool();
        m_state.repeat = std::clamp(settings.value(QStringLiteral("playback/repeat"), 0).toInt(), 0, 2);
        m_exclusiveMode = settings.value(QStringLiteral("playback/exclusive"), false).toBool();
        m_bufferMs = std::clamp(settings.value(QStringLiteral("playback/bufferMs"), 40).toInt(), 15, 250);
        m_targetSampleRate = settings.value(QStringLiteral("playback/targetSampleRate"), 0).toInt();
        const QString dsd =
            settings.value(QStringLiteral("playback/dsdMode"), QStringLiteral("off")).toString();
        m_dsdMode =
            (dsd == QStringLiteral("dsd64") || dsd == QStringLiteral("dsd128")) ? dsd : QStringLiteral("off");
        const QString dMode =
            settings.value(QStringLiteral("dsp/ditherMode"), QStringLiteral("off")).toString();
        m_ditherMode = (dMode == QStringLiteral("tpdf") || dMode == QStringLiteral("shaped"))
                           ? dMode
                           : QStringLiteral("off");
        const int dBits = settings.value(QStringLiteral("dsp/ditherBits"), 0).toInt();
        m_ditherBits = (dBits == 16 || dBits == 24) ? dBits : 0;
        m_crossfadeSeconds =
            std::clamp(settings.value(QStringLiteral("playback/crossfadeSeconds"), 0.0).toDouble(), 0.0, 8.0);
        m_smartCrossfade = settings.value(QStringLiteral("playback/smartCrossfade"), false).toBool();
        m_autoContinue = settings.value(QStringLiteral("playback/autoContinue"), false).toBool();
        m_outputDeviceId = settings.value(QStringLiteral("playback/outputDeviceId")).toString();
        m_dualOutputEnabled = settings.value(QStringLiteral("playback/dualOutputEnabled"), false).toBool();
        m_secondaryOutputDeviceId = settings.value(QStringLiteral("playback/secondaryDeviceId")).toString();
        m_secondaryVolume =
            std::clamp(settings.value(QStringLiteral("playback/secondaryVolume"), 1.0).toDouble(), 0.0, 1.0);
        m_secondaryDelayMs =
            std::clamp(settings.value(QStringLiteral("playback/secondaryDelayMs"), 0).toInt(), -50, 300);
        const QString rg =
            settings.value(QStringLiteral("dsp/replayGainMode"), QStringLiteral("off")).toString();
        m_replayGainMode =
            (rg == QStringLiteral("track") || rg == QStringLiteral("album")) ? rg : QStringLiteral("off");
        m_replayGainTargetLufs = std::clamp(
            settings.value(QStringLiteral("dsp/replayGainTargetLufs"), -18.0).toDouble(), -23.0, -14.0);
        m_limiterCeilingDb =
            std::clamp(settings.value(QStringLiteral("dsp/limiterCeilingDb"), -1.0).toDouble(), -6.0, -0.05);
        m_crossfeedPreset = normalizeCrossfeedName(
            settings.value(QStringLiteral("dsp/crossfeedPreset"), QStringLiteral("off")).toString());
        m_balance = std::clamp(settings.value(QStringLiteral("dsp/balance"), 0.0).toDouble(), -1.0, 1.0);
        m_monoDownmix = settings.value(QStringLiteral("dsp/monoDownmix"), false).toBool();
        m_swapChannels = settings.value(QStringLiteral("dsp/swapChannels"), false).toBool();
        m_stereoWidth =
            std::clamp(settings.value(QStringLiteral("dsp/stereoWidth"), 1.0).toDouble(), 0.0, 2.0);
        const bool savedVocalBool = settings.value(QStringLiteral("dsp/vocalRemover"), false).toBool();
        m_vocalReduction = std::clamp(
            settings.value(QStringLiteral("dsp/vocalReduction"), savedVocalBool ? 1.0 : 0.0).toDouble(), 0.0,
            1.0);
        if (m_vocalReduction < 0.02) {
            m_vocalReduction = 0.0;
        }
        m_vocalRemover = m_vocalReduction > 0.0;
        m_nightDynamics = normalizeNightDynamicsName(
            settings.value(QStringLiteral("dsp/nightDynamics"), QStringLiteral("off")).toString());
        m_tubeWarmth = std::clamp(settings.value(QStringLiteral("dsp/tubeWarmth"), 0.0).toDouble(), 0.0, 1.0);
        const int savedMonoBass = settings.value(QStringLiteral("dsp/monoBassHz"), 0).toInt();
        m_monoBassHz =
            (savedMonoBass == 80 || savedMonoBass == 120 || savedMonoBass == 160) ? savedMonoBass : 0;
        m_channelDelayMs =
            std::clamp(settings.value(QStringLiteral("dsp/channelDelayMs"), 0.0).toDouble(), -2.0, 2.0);
        if (std::abs(m_channelDelayMs) < 0.01) {
            m_channelDelayMs = 0.0;
        }
        m_loudnessCompensation = settings.value(QStringLiteral("dsp/loudnessCompensation"), false).toBool();
        m_silenceSkipMode = normalizeSilenceSkipName(
            settings.value(QStringLiteral("dsp/silenceSkipMode"), QStringLiteral("off")).toString());
        m_subsonicFilter = settings.value(QStringLiteral("dsp/subsonicFilter"), false).toBool();
        m_tiltDb = std::clamp(settings.value(QStringLiteral("dsp/tiltDb"), 0.0).toDouble(), -6.0, 6.0);
        if (std::abs(m_tiltDb) < 0.05) {
            m_tiltDb = 0.0;
        }
        m_channelTrimDb =
            std::clamp(settings.value(QStringLiteral("dsp/channelTrimDb"), 0.0).toDouble(), -3.0, 3.0);
        if (std::abs(m_channelTrimDb) < 0.05) {
            m_channelTrimDb = 0.0;
        }
        m_cdDeEmphasis = settings.value(QStringLiteral("dsp/cdDeEmphasis"), false).toBool();
        m_convolverEnabled = settings.value(QStringLiteral("dsp/convolverEnabled"), false).toBool();
        m_convolverIrPath = settings.value(QStringLiteral("dsp/convolverIrPath")).toString();
        m_convolverWetMix =
            std::clamp(settings.value(QStringLiteral("dsp/convolverWetMix"), 1.0).toDouble(), 0.0, 1.0);
        m_spectrumEnabled = settings.value(QStringLiteral("ui/spectrumEnabled"), true).toBool();
        m_videoBackdropEnabled = settings.value(QStringLiteral("ui/videoBackdropEnabled"), true).toBool();
        m_storyboardEnabled = settings.value(QStringLiteral("ui/storyboardEnabled"), true).toBool();
        m_hitsoundEnabled = settings.value(QStringLiteral("dsp/hitsoundEnabled"), false).toBool();
        m_hitsoundUseBeatmapSamples =
            settings.value(QStringLiteral("dsp/hitsoundUseBeatmapSamples"), true).toBool();
        m_hitsoundGain =
            std::clamp(settings.value(QStringLiteral("dsp/hitsoundGain"), 0.35).toDouble(), 0.05, 1.0);
        m_lastTrackPath = settings.value(QStringLiteral("playback/lastTrackPath")).toString();
        m_lastPosition =
            std::max(0.0, settings.value(QStringLiteral("playback/lastPosition"), 0.0).toDouble());
    }
    m_spectrum.reserve(static_cast<qsizetype>(audio::SpectrumAnalyzer::kDefaultBands));
    for (std::size_t i = 0; i < audio::SpectrumAnalyzer::kDefaultBands; ++i) {
        m_spectrum.append(0.0);
    }
    m_deviceChangeDebounce.setSingleShot(true);
    m_deviceChangeDebounce.setInterval(250);
    connect(&m_deviceChangeDebounce, &QTimer::timeout, this, [this] {
        const bool defaultChanged = m_pendingDefaultDeviceChange;
        m_pendingDefaultDeviceChange = false;
        refreshOutputDevices();
        if (defaultChanged && m_outputDeviceId.isEmpty() && hasTrack()) {
            QMetaObject::invokeMethod(
                m_engine, [e = m_engine] { e->reopenCurrentTrack(); }, Qt::QueuedConnection);
        }
    });
    // Defer COM / WASAPI endpoint notification registration until after the first frame so
    // loading MMDevApi/AudioSes never blocks cold startup.
    QTimer::singleShot(250, this, [this] {
        const QPointer<PlaybackController> guard(this);
        auto watcher = audio::AudioOutput::watchDevices([guard](bool defaultChanged) {
            if (!guard) {
                return;
            }
            QMetaObject::invokeMethod(
                guard.data(),
                [guard, defaultChanged] {
                    if (!guard) {
                        return;
                    }
                    guard->m_pendingDefaultDeviceChange =
                        guard->m_pendingDefaultDeviceChange || defaultChanged;
                    guard->m_deviceChangeDebounce.start();
                },
                Qt::QueuedConnection);
        });
        m_deviceWatcher = {watcher.release(),
                           [](void* p) { delete static_cast<audio::AudioOutput::DeviceWatcher*>(p); }};
    });

    m_sleepTimer.setInterval(1000);
    connect(&m_sleepTimer, &QTimer::timeout, this, [this] {
        if (m_sleepTimerRemaining <= 1) {
            m_sleepTimer.stop();
            m_sleepTimerRemaining = 0;
            emit sleepTimerChanged();
            QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->pausePlayback(); }, Qt::QueuedConnection);
            return;
        }
        --m_sleepTimerRemaining;
        emit sleepTimerChanged();
    });

    m_thread.setObjectName(QStringLiteral("playback"));
    m_engine = new PlaybackEngine(this);
    m_engine->moveToThread(&m_thread);
    m_thread.start(QThread::HighPriority);
    const double gain = gainFor(m_volume);
    const double speed = m_speed;
    const double pitchSemitones = m_pitchSemitones;
    const bool preservePitch = m_preservePitch;
    const QString stretchAlgorithm = m_stretchAlgorithm;
    const audio::EqSettings eqSettings = *m_eqSettings;
    const audio::ConvolverSettings convolverSettings{
        m_convolverEnabled,
        m_convolverIrPath.isEmpty() ? std::filesystem::path()
                                    : std::filesystem::path(m_convolverIrPath.toStdWString()),
        m_convolverWetMix, 0.0};
    const double volumeAttenDb = std::clamp((1.0 - m_volume) * kVolumeRangeDb, 0.0, 50.0);
    const audio::SpatialSettings spatialSettings{toCrossfeedPreset(m_crossfeedPreset),
                                                 m_balance,
                                                 m_monoDownmix,
                                                 m_swapChannels,
                                                 m_stereoWidth,
                                                 m_vocalRemover,
                                                 toNightDynamicsMode(m_nightDynamics),
                                                 m_tubeWarmth,
                                                 toMonitorMode(m_monitorMode),
                                                 m_monoBassHz,
                                                 m_channelDelayMs,
                                                 m_loudnessCompensation,
                                                 volumeAttenDb,
                                                 m_subsonicFilter,
                                                 m_tiltDb,
                                                 m_channelTrimDb,
                                                 m_cdDeEmphasis,
                                                 m_vocalReduction};
    const bool spectrumEnabled = m_spectrumEnabled;
    const bool shuffle = m_state.shuffle;
    const int repeat = m_state.repeat;
    const bool exclusive = m_exclusiveMode;
    const int bufferMs = m_bufferMs;
    const int targetSampleRate = m_targetSampleRate;
    const QString dsdMode = m_dsdMode;
    const QString ditherMode = m_ditherMode;
    const int ditherBits = m_ditherBits;
    const double crossfadeSeconds = m_crossfadeSeconds;
    const bool smartCrossfade = m_smartCrossfade;
    const QString deviceId = m_outputDeviceId;
    const QString secondaryDeviceId = m_dualOutputEnabled ? m_secondaryOutputDeviceId : QString();
    const double secondaryGain = gainFor(m_secondaryVolume);
    const int secondaryDelayMs = m_secondaryDelayMs;
    const QString rgMode = m_replayGainMode;
    const double rgTargetLufs = m_replayGainTargetLufs;
    const double limCeilingDb = m_limiterCeilingDb;
    const bool hsEnabled = m_hitsoundEnabled;
    const bool hsUseCustom = m_hitsoundUseBeatmapSamples;
    const double hsGain = m_hitsoundGain;
    const audio::SilenceSkipMode silMode = toSilenceSkipMode(m_silenceSkipMode);
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, gain, speed, pitchSemitones, preservePitch, stretchAlgorithm, eqSettings,
         convolverSettings, spatialSettings, spectrumEnabled, shuffle, repeat, exclusive, bufferMs,
         targetSampleRate, dsdMode, ditherMode, ditherBits, crossfadeSeconds, smartCrossfade, deviceId,
         secondaryDeviceId, secondaryGain, secondaryDelayMs, rgMode, rgTargetLufs, limCeilingDb, hsEnabled,
         hsUseCustom, hsGain, silMode] {
            e->start(gain, speed, pitchSemitones, preservePitch, stretchAlgorithm, eqSettings,
                     convolverSettings, spatialSettings, spectrumEnabled, shuffle, repeat, exclusive,
                     bufferMs, targetSampleRate, dsdMode, ditherMode, ditherBits, crossfadeSeconds,
                     smartCrossfade, deviceId, rgMode);
            e->setDualOutput(secondaryDeviceId, secondaryGain, secondaryDelayMs, false);
            e->setReplayGainTargetLufs(rgTargetLufs);
            e->setLimiterCeilingDb(limCeilingDb);
            e->setHitsoundEnabled(hsEnabled);
            e->setHitsoundUseCustomSamples(hsUseCustom);
            e->setHitsoundGain(hsGain);
            e->setSilenceSkipMode(silMode);
        },
        Qt::QueuedConnection);
}

void PlaybackController::setSilentOutput(bool silent) {
    g_silentOutput = silent;
}

PlaybackController::~PlaybackController() {
    m_deviceWatcher.reset();
    m_deviceChangeDebounce.stop();
    ++m_inspectGeneration;
    ++m_accentGeneration;
    m_sleepTimer.stop();
    QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->shutdown(); }, Qt::BlockingQueuedConnection);
    // Saved once at exit: a dragged slider would otherwise write the file on every step.
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/volume"), m_volume);
    settings.setValue(QStringLiteral("playback/speed"), m_speed);
    settings.setValue(QStringLiteral("playback/preservePitch"), m_preservePitch);
    settings.setValue(QStringLiteral("playback/stretchAlgorithm"), m_stretchAlgorithm);
    settings.setValue(QStringLiteral("dsp/eqEnabled"), m_eqSettings->enabled);
    settings.setValue(QStringLiteral("dsp/eqPreamp"), m_eqSettings->preampDb);
    settings.setValue(QStringLiteral("dsp/eqPreset"), m_eqPreset);
    settings.setValue(QStringLiteral("dsp/eqBands"), serializeEqBands(m_eqSettings->bands));
    settings.setValue(QStringLiteral("dsp/replayGainMode"), m_replayGainMode);
    settings.setValue(QStringLiteral("dsp/replayGainTargetLufs"), m_replayGainTargetLufs);
    settings.setValue(QStringLiteral("dsp/limiterCeilingDb"), m_limiterCeilingDb);
    settings.setValue(QStringLiteral("dsp/crossfeedPreset"), m_crossfeedPreset);
    settings.setValue(QStringLiteral("dsp/balance"), m_balance);
    settings.setValue(QStringLiteral("dsp/monoDownmix"), m_monoDownmix);
    settings.setValue(QStringLiteral("dsp/swapChannels"), m_swapChannels);
    settings.setValue(QStringLiteral("dsp/stereoWidth"), m_stereoWidth);
    settings.setValue(QStringLiteral("dsp/vocalRemover"), m_vocalRemover);
    settings.setValue(QStringLiteral("dsp/vocalReduction"), m_vocalReduction);
    settings.setValue(QStringLiteral("dsp/nightDynamics"), m_nightDynamics);
    settings.setValue(QStringLiteral("dsp/tubeWarmth"), m_tubeWarmth);
    settings.setValue(QStringLiteral("dsp/monoBassHz"), m_monoBassHz);
    settings.setValue(QStringLiteral("dsp/channelDelayMs"), m_channelDelayMs);
    settings.setValue(QStringLiteral("dsp/loudnessCompensation"), m_loudnessCompensation);
    settings.setValue(QStringLiteral("dsp/silenceSkipMode"), m_silenceSkipMode);
    settings.setValue(QStringLiteral("dsp/subsonicFilter"), m_subsonicFilter);
    settings.setValue(QStringLiteral("dsp/tiltDb"), m_tiltDb);
    settings.setValue(QStringLiteral("dsp/channelTrimDb"), m_channelTrimDb);
    settings.setValue(QStringLiteral("dsp/cdDeEmphasis"), m_cdDeEmphasis);
    settings.setValue(QStringLiteral("ui/spectrumEnabled"), m_spectrumEnabled);
    settings.setValue(QStringLiteral("ui/videoBackdropEnabled"), m_videoBackdropEnabled);
    settings.setValue(QStringLiteral("ui/storyboardEnabled"), m_storyboardEnabled);
    settings.setValue(QStringLiteral("playback/shuffle"), m_state.shuffle);
    settings.setValue(QStringLiteral("playback/repeat"), m_state.repeat);
    settings.setValue(QStringLiteral("playback/exclusive"), m_exclusiveMode);
    settings.setValue(QStringLiteral("playback/bufferMs"), m_bufferMs);
    settings.setValue(QStringLiteral("playback/targetSampleRate"), m_targetSampleRate);
    settings.setValue(QStringLiteral("playback/dsdMode"), m_dsdMode);
    settings.setValue(QStringLiteral("playback/outputDeviceId"), m_outputDeviceId);
    settings.setValue(QStringLiteral("playback/dualOutputEnabled"), m_dualOutputEnabled);
    settings.setValue(QStringLiteral("playback/secondaryDeviceId"), m_secondaryOutputDeviceId);
    settings.setValue(QStringLiteral("playback/secondaryVolume"), m_secondaryVolume);
    settings.setValue(QStringLiteral("playback/secondaryDelayMs"), m_secondaryDelayMs);
    const QString lastPath = currentPath();
    const bool isEphemeralPath =
        lastPath.isEmpty() || lastPath.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
        lastPath.startsWith(QLatin1String("https://"), Qt::CaseInsensitive) ||
        QDir::fromNativeSeparators(lastPath).contains(QLatin1String("/cache/streams/"), Qt::CaseInsensitive);
    if (!isEphemeralPath) {
        settings.setValue(QStringLiteral("playback/lastTrackPath"), lastPath);
        settings.setValue(QStringLiteral("playback/lastPosition"), m_state.position);
    }
    if (m_streamOpenCancel) {
        m_streamOpenCancel->store(true, std::memory_order_release);
    }
    m_thread.quit();
    m_thread.wait();
    delete m_engine;
}

std::shared_ptr<std::atomic_bool> PlaybackController::resetStreamOpenCancel() {
    if (m_streamOpenCancel) {
        m_streamOpenCancel->store(true, std::memory_order_release);
    }
    m_streamOpenCancel = std::make_shared<std::atomic_bool>(false);
    return m_streamOpenCancel;
}

void PlaybackController::setOnlineQueueActive(bool active) {
    if (m_onlineQueueActive == active) {
        return;
    }
    m_onlineQueueActive = active;
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, active] { e->setExternalOnlineQueue(active); }, Qt::QueuedConnection);
}

const PlaybackController::Track* PlaybackController::current() const {
    if (m_state.index < 0 || m_state.index >= static_cast<int>(m_queue.size())) {
        return nullptr;
    }
    return &m_queue[static_cast<std::size_t>(m_state.index)];
}

QString PlaybackController::title() const {
    if (m_state.liveStream && !m_state.liveStreamTitle.isEmpty()) {
        return m_state.liveStreamTitle;
    }
    return current() ? current()->title : QString();
}

QString PlaybackController::artist() const {
    return current() ? current()->artist : QString();
}

QString PlaybackController::album() const {
    return current() ? current()->album : QString();
}

double PlaybackController::currentBpm() const {
    if (const Track* cur = current()) {
        if (std::isfinite(cur->hintBpm) && cur->hintBpm >= 40.0 && cur->hintBpm <= 300.0) {
            return cur->hintBpm;
        }
    }
    if (!m_beatTimingPoints.isEmpty()) {
        const double beatLen =
            m_beatTimingPoints.first().toMap().value(QStringLiteral("beatLengthMs")).toDouble();
        if (std::isfinite(beatLen) && beatLen >= 200.0 && beatLen <= 1500.0) {
            return 60000.0 / beatLen;
        }
    }
    return 0.0;
}

QString PlaybackController::titleFont() const {
    return design::Fonts::familyForText(title());
}

QString PlaybackController::artistFont() const {
    return design::Fonts::familyForText(artist());
}

QUrl PlaybackController::artwork() const {
    return current() ? current()->artwork : QUrl();
}

QString PlaybackController::currentPath() const {
    return current() ? current()->path : QString();
}

QString PlaybackController::videoPath() const {
    const Track* t = current();
    if (t == nullptr) {
        return {};
    }
    const QString custom = UserLibrary::trackCustomVideoPath(t->path);
    if (!custom.isEmpty()) {
        return custom;
    }
    if (!t->videoPath.isEmpty()) {
        return t->videoPath;
    }
    if (!m_companionVideoPath.isEmpty()) {
        return m_companionVideoPath;
    }
    if (!m_onlineMvPath.isEmpty() && !m_onlineMvTrackPath.isEmpty() && m_onlineMvTrackPath == t->path) {
        return m_onlineMvPath;
    }
    return {};
}

void PlaybackController::setOnlineMvVideoPath(const QString& trackPath, const QString& videoFilePath) {
    const QString cleanedTrack = trackPath.trimmed();
    const QString cleanedVideo = videoFilePath.trimmed();
    if (cleanedVideo.isEmpty() || cleanedTrack.isEmpty()) {
        const bool had = !m_onlineMvPath.isEmpty();
        m_onlineMvTrackPath.clear();
        m_onlineMvPath.clear();
        if (had) {
            emit trackChanged();
        }
        return;
    }
    const Track* t = current();
    if (t == nullptr || t->path != cleanedTrack) {
        return;
    }
    m_onlineMvTrackPath = cleanedTrack;
    m_onlineMvPath = cleanedVideo;
    setVideoBackdropEnabled(true);
    emit trackChanged();
}

int PlaybackController::videoOffsetMs() const {
    const Track* t = current();
    if (t == nullptr) {
        return 0;
    }
    if (!UserLibrary::trackCustomVideoPath(t->path).isEmpty()) {
        return UserLibrary::trackCustomVideoOffsetMs(t->path);
    }
    return !t->videoPath.isEmpty() ? t->videoOffsetMs : m_companionVideoOffsetMs;
}

bool PlaybackController::hasVideo() const {
    return !videoPath().isEmpty();
}

bool PlaybackController::bindCustomVideo(const QUrl& fileUrl) {
    const Track* t = current();
    if (t == nullptr || !fileUrl.isLocalFile()) {
        return false;
    }
    const QString local = fileUrl.toLocalFile();
    const QFileInfo info(local);
    const QString ext = info.suffix().toLower();
    if (!info.isFile() ||
        (ext != QStringLiteral("mp4") && ext != QStringLiteral("mkv") && ext != QStringLiteral("avi") &&
         ext != QStringLiteral("webm") && ext != QStringLiteral("mov") && ext != QStringLiteral("m4v"))) {
        return false;
    }
    UserLibrary::setTrackCustomVideo(t->path, local, 0);
    setVideoBackdropEnabled(true);
    emit trackChanged();
    return true;
}

void PlaybackController::clearCustomVideo() {
    const Track* t = current();
    if (t == nullptr) {
        return;
    }
    UserLibrary::setTrackCustomVideo(t->path, QString(), 0);
    emit trackChanged();
}

void PlaybackController::adjustVideoOffsetMs(int deltaMs) {
    const Track* t = current();
    if (t == nullptr) {
        return;
    }
    const QString custom = UserLibrary::trackCustomVideoPath(t->path);
    if (custom.isEmpty()) {
        return;
    }
    const int next = std::clamp(UserLibrary::trackCustomVideoOffsetMs(t->path) + deltaMs, -60000, 60000);
    UserLibrary::setTrackCustomVideo(t->path, custom, next);
    emit trackChanged();
}

void PlaybackController::setVideoBackdropEnabled(bool enabled) {
    if (enabled == m_videoBackdropEnabled) {
        return;
    }
    m_videoBackdropEnabled = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/videoBackdropEnabled"), enabled);
    emit videoBackdropEnabledChanged();
}

QString PlaybackController::storyboardPath() const {
    const Track* t = current();
    if (t == nullptr) {
        return {};
    }
    return !t->storyboardPath.isEmpty() ? t->storyboardPath : m_companionStoryboardPath;
}

int PlaybackController::storyboardOffsetMs() const {
    const Track* t = current();
    if (t == nullptr || !t->storyboardPath.isEmpty()) {
        return 0;
    }
    return m_companionStoryboardPath.isEmpty() ? 0 : m_companionStoryboardOffsetMs;
}

bool PlaybackController::hasStoryboard() const {
    return !storyboardPath().isEmpty();
}

void PlaybackController::setCompanionLibrary(LibraryModel* library) {
    m_companionLibrary = library;
}

QString PlaybackController::companionLabel() const {
    if (m_companionSource == QLatin1String("osu") || m_companionSource == QLatin1String("osu_lazer")) {
        return QStringLiteral("osu!");
    }
    if (m_companionSource == QLatin1String("malody")) {
        return QStringLiteral("Malody");
    }
    return {};
}

void PlaybackController::setStoryboardEnabled(bool enabled) {
    if (enabled == m_storyboardEnabled) {
        return;
    }
    m_storyboardEnabled = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("ui/storyboardEnabled"), enabled);
    emit storyboardEnabledChanged();
}

void PlaybackController::setHitsoundEnabled(bool enabled) {
    if (enabled == m_hitsoundEnabled) {
        return;
    }
    m_hitsoundEnabled = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/hitsoundEnabled"), enabled);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, enabled] { e->setHitsoundEnabled(enabled); }, Qt::QueuedConnection);
    emit hitsoundChanged();
}

void PlaybackController::setHitsoundGain(double gain) {
    const double norm = std::round(std::clamp(gain, 0.05, 1.0) * 100.0) / 100.0;
    if (std::abs(norm - m_hitsoundGain) < 0.005) {
        return;
    }
    m_hitsoundGain = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/hitsoundGain"), norm);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, norm] { e->setHitsoundGain(norm); }, Qt::QueuedConnection);
    emit hitsoundChanged();
}

void PlaybackController::setHitsoundUseBeatmapSamples(bool use) {
    if (use == m_hitsoundUseBeatmapSamples) {
        return;
    }
    m_hitsoundUseBeatmapSamples = use;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/hitsoundUseBeatmapSamples"), use);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, use] { e->setHitsoundUseCustomSamples(use); }, Qt::QueuedConnection);
    emit hitsoundChanged();
}

QVariantList PlaybackController::upNext() const {
    QVariantList list;
    for (const int entry : m_state.upNext) {
        if (entry < 0 || entry >= static_cast<int>(m_queue.size())) {
            continue;
        }
        const Track& t = m_queue[static_cast<std::size_t>(entry)];
        list.append(QVariantMap{{QStringLiteral("entry"), entry},
                                {QStringLiteral("title"), t.title},
                                {QStringLiteral("artist"), t.artist},
                                {QStringLiteral("titleFont"), design::Fonts::familyForText(t.title)},
                                {QStringLiteral("artistFont"), design::Fonts::familyForText(t.artist)},
                                {QStringLiteral("artwork"), t.artwork},
                                {QStringLiteral("duration"), t.duration}});
    }
    return list;
}

double PlaybackController::upNextDurationSeconds() const {
    double total = 0.0;
    for (const int entry : m_state.upNext) {
        if (entry < 0 || entry >= static_cast<int>(m_queue.size())) {
            continue;
        }
        const double d = m_queue[static_cast<std::size_t>(entry)].duration;
        if (d > 0.0) {
            total += d;
        }
    }
    return total;
}

QStringList PlaybackController::queueTrackPaths() const {
    QStringList paths;
    QSet<int> seen;
    if (m_state.index >= 0 && m_state.index < static_cast<int>(m_queue.size())) {
        seen.insert(m_state.index);
        const QString& p = m_queue[static_cast<std::size_t>(m_state.index)].path;
        if (!p.isEmpty()) {
            paths.append(p);
        }
    }
    for (const int entry : m_state.upNext) {
        if (entry < 0 || entry >= static_cast<int>(m_queue.size()) || seen.contains(entry)) {
            continue;
        }
        seen.insert(entry);
        const QString& p = m_queue[static_cast<std::size_t>(entry)].path;
        if (!p.isEmpty()) {
            paths.append(p);
        }
    }
    return paths;
}

void PlaybackController::setVolume(double volume) {
    volume = std::clamp(volume, 0.0, 1.0);
    if (volume == m_volume) {
        return;
    }
    m_volume = volume;
    const double gain = gainFor(volume);
    QMetaObject::invokeMethod(m_engine, [e = m_engine, gain] { e->setGain(gain); }, Qt::QueuedConnection);
    if (m_loudnessCompensation) {
        pushSpatialToEngine();
    }
    emit volumeChanged();
}

void PlaybackController::setSpeed(double speed) {
    speed = normalizeSpeed(speed);
    if (speed == m_speed) {
        return;
    }
    m_speed = speed;
    if (m_rememberTrackSpeed && !m_restoringTrackSpeed) {
        const QString path = currentPath();
        if (!path.isEmpty()) {
            UserLibrary::setTrackSpeedPitch(path, m_speed, m_pitchSemitones);
        }
    }
    QMetaObject::invokeMethod(m_engine, [e = m_engine, speed] { e->setSpeed(speed); }, Qt::QueuedConnection);
    emit speedChanged();
}

void PlaybackController::setPitchSemitones(double semitones) {
    semitones = std::round(std::clamp(semitones, -12.0, 12.0) * 10.0) / 10.0;
    if (std::abs(semitones) < 0.05) {
        semitones = 0.0;
    }
    if (semitones == m_pitchSemitones) {
        return;
    }
    m_pitchSemitones = semitones;
    if (m_rememberTrackSpeed && !m_restoringTrackSpeed) {
        const QString path = currentPath();
        if (!path.isEmpty()) {
            UserLibrary::setTrackSpeedPitch(path, m_speed, m_pitchSemitones);
        }
    }
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, semitones] { e->setPitchSemitones(semitones); }, Qt::QueuedConnection);
    emit speedChanged();
}

void PlaybackController::setPreservePitch(bool preserve) {
    if (preserve == m_preservePitch) {
        return;
    }
    m_preservePitch = preserve;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/preservePitch"), preserve);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, preserve] { e->setPreservePitch(preserve); }, Qt::QueuedConnection);
    emit speedChanged();
}

void PlaybackController::setStretchAlgorithm(const QString& algorithm) {
    const QString normalized = algorithm == QStringLiteral("signalsmith") ? QStringLiteral("signalsmith")
                                                                          : QStringLiteral("rubberband");
    if (normalized == m_stretchAlgorithm) {
        return;
    }
    m_stretchAlgorithm = normalized;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/stretchAlgorithm"), normalized);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, normalized] { e->setStretchAlgorithm(normalized); }, Qt::QueuedConnection);
    emit speedChanged();
}

void PlaybackController::setRememberTrackSpeed(bool remember) {
    if (remember == m_rememberTrackSpeed) {
        return;
    }
    m_rememberTrackSpeed = remember;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/rememberTrackSpeed"), remember);
    if (remember) {
        const QString path = currentPath();
        if (!path.isEmpty()) {
            UserLibrary::setTrackSpeedPitch(path, m_speed, m_pitchSemitones);
        }
    }
    emit speedChanged();
}

void PlaybackController::pushEqToEngine() {
    const audio::EqSettings snapshot = *m_eqSettings;
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, snapshot] { e->setEqualizer(snapshot); }, Qt::QueuedConnection);
    emit eqChanged();
}

bool PlaybackController::eqEnabled() const {
    return m_eqSettings->enabled;
}

bool PlaybackController::eqActive() const {
    return m_eqSettings->isActive();
}

double PlaybackController::eqPreampDb() const {
    return m_eqSettings->preampDb;
}

QVariantList PlaybackController::eqBands() const {
    QVariantList list;
    list.reserve(static_cast<qsizetype>(m_eqSettings->bands.size()));
    for (std::size_t i = 0; i < m_eqSettings->bands.size(); ++i) {
        const audio::EqBand& b = m_eqSettings->bands[i];
        QString typeStr = QStringLiteral("peak");
        if (b.type == audio::FilterType::LowShelf) {
            typeStr = QStringLiteral("lowshelf");
        } else if (b.type == audio::FilterType::HighShelf) {
            typeStr = QStringLiteral("highshelf");
        } else if (b.type == audio::FilterType::LowPass) {
            typeStr = QStringLiteral("lowpass");
        } else if (b.type == audio::FilterType::HighPass) {
            typeStr = QStringLiteral("highpass");
        } else if (b.type == audio::FilterType::Notch) {
            typeStr = QStringLiteral("notch");
        }
        list.append(QVariantMap{{QStringLiteral("index"), static_cast<int>(i)},
                                {QStringLiteral("type"), typeStr},
                                {QStringLiteral("frequency"), b.frequencyHz},
                                {QStringLiteral("label"), formatFrequencyLabel(b.frequencyHz)},
                                {QStringLiteral("gainDb"), b.gainDb},
                                {QStringLiteral("q"), b.q},
                                {QStringLiteral("enabled"), b.enabled}});
    }
    return list;
}

void PlaybackController::setEqEnabled(bool enabled) {
    if (enabled == m_eqSettings->enabled) {
        return;
    }
    m_eqSettings->enabled = enabled;
    if (!enabled) {
        m_eqSettings->soloBandIndex = -1;
    }
    pushEqToEngine();
}

int PlaybackController::eqSoloBand() const {
    return m_eqSettings->soloBandIndex;
}

void PlaybackController::setEqSoloBand(int bandIndex) {
    const int clamped =
        (bandIndex >= 0 && static_cast<std::size_t>(bandIndex) < m_eqSettings->bands.size()) ? bandIndex : -1;
    if (clamped == m_eqSettings->soloBandIndex) {
        return;
    }
    m_eqSettings->soloBandIndex = clamped;
    pushEqToEngine();
}

void PlaybackController::setAutoContinue(bool enabled) {
    if (enabled == m_autoContinue) {
        return;
    }
    m_autoContinue = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/autoContinue"), m_autoContinue);
    emit modesChanged();
}

void PlaybackController::setEqPreampDb(double preampDb) {
    preampDb = std::round(std::clamp(preampDb, -12.0, 6.0) * 10.0) / 10.0;
    if (std::abs(preampDb - m_eqSettings->preampDb) < 1e-4) {
        return;
    }
    m_eqSettings->preampDb = preampDb;
    pushEqToEngine();
}

double PlaybackController::autoLevelEqPreamp() {
    const double rec = audio::ParametricEq::recommendedPreampDb(*m_eqSettings, 48000);
    setEqPreampDb(rec);
    return rec;
}

void PlaybackController::setEqBandGain(int index, double gainDb) {
    if (index < 0 || index >= static_cast<int>(m_eqSettings->bands.size())) {
        return;
    }
    gainDb = std::round(std::clamp(gainDb, -12.0, 12.0) * 10.0) / 10.0;
    audio::EqBand& band = m_eqSettings->bands[static_cast<std::size_t>(index)];
    if (std::abs(gainDb - band.gainDb) < 1e-4) {
        return;
    }
    band.gainDb = gainDb;
    band.enabled = true;
    m_eqSettings->enabled = true;
    m_eqPreset = QStringLiteral("custom");
    pushEqToEngine();
}

void PlaybackController::setEqBandParams(int index, const QString& type, double frequencyHz, double q,
                                         double gainDb) {
    if (index < 0 || index >= static_cast<int>(m_eqSettings->bands.size())) {
        return;
    }
    audio::FilterType nextType = audio::FilterType::Peaking;
    if (type == QLatin1String("lowshelf")) {
        nextType = audio::FilterType::LowShelf;
    } else if (type == QLatin1String("highshelf")) {
        nextType = audio::FilterType::HighShelf;
    } else if (type == QLatin1String("lowpass")) {
        nextType = audio::FilterType::LowPass;
    } else if (type == QLatin1String("highpass")) {
        nextType = audio::FilterType::HighPass;
    } else if (type == QLatin1String("notch")) {
        nextType = audio::FilterType::Notch;
    }
    const double nextFreq = std::round(std::clamp(frequencyHz, 20.0, 20000.0));
    const double nextQ = std::round(std::clamp(q, 0.3, 10.0) * 100.0) / 100.0;
    const double nextGain = std::round(std::clamp(gainDb, -12.0, 12.0) * 10.0) / 10.0;
    audio::EqBand& band = m_eqSettings->bands[static_cast<std::size_t>(index)];
    if (band.type == nextType && std::abs(band.frequencyHz - nextFreq) < 0.5 &&
        std::abs(band.q - nextQ) < 1e-3 && std::abs(band.gainDb - nextGain) < 1e-4) {
        return;
    }
    band.type = nextType;
    band.frequencyHz = nextFreq;
    band.q = nextQ;
    band.gainDb = nextGain;
    band.enabled = true;
    m_eqSettings->enabled = true;
    m_eqPreset = QStringLiteral("custom");
    pushEqToEngine();
}

void PlaybackController::setEqBandEnabled(int index, bool enabled) {
    if (index < 0 || index >= static_cast<int>(m_eqSettings->bands.size())) {
        return;
    }
    audio::EqBand& band = m_eqSettings->bands[static_cast<std::size_t>(index)];
    if (band.enabled == enabled) {
        return;
    }
    band.enabled = enabled;
    m_eqPreset = QStringLiteral("custom");
    pushEqToEngine();
}

void PlaybackController::applyEqPreset(const QString& preset) {
    struct PresetDef {
        const char* id;
        double preamp;
        double gains[10];
    };
    static constexpr PresetDef kPresets[] = {
        {"flat", 0.0, {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0}},
        {"bass", -3.0, {4.5, 4.0, 3.0, 1.5, 0.0, -0.5, 0.0, 0.5, 1.0, 1.0}},
        {"vocal", -2.0, {-1.5, -1.0, 0.0, 1.0, 2.5, 3.5, 3.0, 1.5, 0.5, 0.0}},
        {"acoustic", -2.0, {1.5, 1.0, 0.5, 0.5, 1.0, 1.0, 2.0, 2.5, 2.0, 1.5}},
        {"electronic", -3.0, {4.0, 3.5, 1.5, -0.5, -1.5, 0.0, 1.5, 3.0, 3.5, 3.0}},
        // Reference headphone Harman 2018 over-ear / IEM compensation curves (10-band octave centers:
        // 31, 62, 125, 250, 500, 1k, 2k, 4k, 8k, 16k Hz) with safe negative headroom.
        {"harman", -3.5, {3.5, 2.5, 0.5, -1.0, 0.0, 0.5, 1.5, 2.5, 0.5, -1.0}},
        {"hd600", -4.5, {4.5, 3.0, 0.0, -1.0, -0.5, -0.5, 0.5, -1.5, 1.0, 1.5}},
        {"hd650", -4.5, {4.5, 2.5, -1.0, -2.0, -0.5, 0.0, 1.0, 1.5, 1.5, 2.0}},
        {"sundara", -4.0, {4.0, 2.5, 0.5, 0.0, 0.0, -0.5, 2.0, -0.5, -1.5, 0.5}},
        {"airpodspro2", -2.0, {1.5, 0.5, -1.0, -1.5, 0.0, 0.5, 1.5, 1.0, 0.5, 1.0}},
    };
    for (const PresetDef& def : kPresets) {
        if (preset == QLatin1StringView(def.id)) {
            m_eqSettings->bands = audio::defaultTenBandEq();
            for (std::size_t i = 0; i < 10; ++i) {
                m_eqSettings->bands[i].gainDb = def.gains[i];
            }
            m_eqSettings->preampDb = def.preamp;
            m_eqSettings->enabled = (preset != QStringLiteral("flat"));
            m_eqPreset = preset;
            pushEqToEngine();
            return;
        }
    }
}

void PlaybackController::resetEq() {
    m_eqSettings->soloBandIndex = -1;
    applyEqPreset(QStringLiteral("flat"));
}

namespace {

QString opraCachePath() {
    const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return cacheDir + QStringLiteral("/opra_v1.jsonl");
}

} // namespace

int PlaybackController::opraProfileCount() const {
    return m_opraCatalog ? static_cast<int>(m_opraCatalog->size()) : 0;
}

void PlaybackController::ensureOpraCatalogLoaded() {
    if (m_opraCacheChecked || m_opraSyncing) {
        return;
    }
    m_opraCacheChecked = true;
    const QString path = opraCachePath();
    if (!QFileInfo::exists(path)) {
        return;
    }
    const QPointer<PlaybackController> self(this);
    QThreadPool::globalInstance()->start([self, path] {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            return;
        }
        const QByteArray bytes = f.readAll();
        auto parsed = std::make_shared<std::vector<audio::OpraHeadphoneProfile>>(audio::parseOpraJsonl(
            std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size()))));
        QMetaObject::invokeMethod(
            self,
            [self, parsed = std::move(parsed)]() mutable {
                if (!self) {
                    return;
                }
                self->m_opraCatalog = std::move(parsed);
                emit self->opraCatalogChanged();
            },
            Qt::QueuedConnection);
    });
}

void PlaybackController::syncOpraCatalog() {
    if (m_opraSyncing) {
        return;
    }
    m_opraSyncing = true;
    m_opraStatus = tr("Downloading OPRA catalog…");
    emit opraCatalogChanged();

    auto* nam = new QNetworkAccessManager(this);
    const QNetworkProxy proxy = AppSettings::parseNetworkProxy(AppSettings().networkProxyUrl());
    if (proxy.type() != QNetworkProxy::NoProxy) {
        nam->setProxy(proxy);
    }

    QNetworkRequest req(QUrl(
        QStringLiteral("https://raw.githubusercontent.com/opra-project/OPRA/main/dist/database_v1.jsonl")));
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("Opus/1.0 (+https://github.com/opra-project/OPRA)"));
    req.setTransferTimeout(45000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    QNetworkReply* reply = nam->get(req);
    const QPointer<PlaybackController> self(this);
    connect(reply, &QNetworkReply::finished, this, [self, nam, reply] {
        const auto err = reply->error();
        const QString errStr = reply->errorString();
        const QByteArray payload = (err == QNetworkReply::NoError) ? reply->readAll() : QByteArray{};
        reply->deleteLater();
        nam->deleteLater();

        if (!self) {
            return;
        }
        if (err != QNetworkReply::NoError || payload.isEmpty()) {
            self->m_opraSyncing = false;
            self->m_opraStatus = tr("Sync failed: %1").arg(errStr);
            emit self->opraCatalogChanged();
            return;
        }

        const QString path = opraCachePath();
        QThreadPool::globalInstance()->start([self, path, payload] {
            const QFileInfo fi(path);
            QDir().mkpath(fi.absolutePath());
            QSaveFile sf(path);
            if (sf.open(QIODevice::WriteOnly)) {
                sf.write(payload);
                (void)sf.commit();
            }
            auto parsed = std::make_shared<std::vector<audio::OpraHeadphoneProfile>>(audio::parseOpraJsonl(
                std::string_view(payload.constData(), static_cast<std::size_t>(payload.size()))));
            QMetaObject::invokeMethod(
                self,
                [self, parsed = std::move(parsed)]() mutable {
                    if (!self) {
                        return;
                    }
                    self->m_opraCacheChecked = true;
                    self->m_opraCatalog = std::move(parsed);
                    self->m_opraSyncing = false;
                    self->m_opraStatus = tr("Synced %1 OPRA profiles").arg(self->opraProfileCount());
                    emit self->opraCatalogChanged();
                },
                Qt::QueuedConnection);
        });
    });
}

QVariantList PlaybackController::searchHeadphonePresets(const QString& query) const {
    const std::string qUtf8 = query.toStdString();
    QVariantList out;
    if (m_opraCatalog && !m_opraCatalog->empty()) {
        const auto opraMatches = audio::searchOpraProfiles(*m_opraCatalog, qUtf8, 60);
        out.reserve(static_cast<qsizetype>(opraMatches.size()) + 16);
        for (const audio::OpraHeadphoneProfile* p : opraMatches) {
            out.append(QVariantMap{
                {QStringLiteral("id"), QStringLiteral("opra:") + QString::fromStdString(p->id)},
                {QStringLiteral("brand"), QString::fromStdString(p->brand)},
                {QStringLiteral("model"), QString::fromStdString(p->model)},
                {QStringLiteral("formFactor"), QString::fromStdString(p->formFactor)},
                {QStringLiteral("author"), QString::fromStdString(p->author)},
                {QStringLiteral("details"), QString::fromStdString(p->details)},
                {QStringLiteral("preampDb"), p->preampDb},
            });
        }
    }
    const auto matches = audio::searchHeadphoneProfiles(qUtf8);
    for (const audio::HeadphoneProfile* p : matches) {
        if (out.size() >= 75) {
            break;
        }
        out.append(QVariantMap{
            {QStringLiteral("id"), QString::fromUtf8(p->id.data(), static_cast<qsizetype>(p->id.size()))},
            {QStringLiteral("brand"),
             QString::fromUtf8(p->brand.data(), static_cast<qsizetype>(p->brand.size()))},
            {QStringLiteral("model"),
             QString::fromUtf8(p->model.data(), static_cast<qsizetype>(p->model.size()))},
            {QStringLiteral("formFactor"),
             QString::fromUtf8(p->formFactor.data(), static_cast<qsizetype>(p->formFactor.size()))},
            {QStringLiteral("author"), QStringLiteral("Built-in")},
            {QStringLiteral("details"), QString()},
            {QStringLiteral("preampDb"), p->preampDb},
        });
    }
    return out;
}

bool PlaybackController::applyHeadphonePreset(const QString& id) {
    if (id.startsWith(QLatin1String("opra:")) && m_opraCatalog) {
        const std::string rawId = id.mid(5).toStdString();
        const audio::OpraHeadphoneProfile* opra = audio::findOpraProfile(*m_opraCatalog, rawId);
        if (opra == nullptr) {
            return false;
        }
        *m_eqSettings = audio::toEqSettings(*opra);
        m_eqPreset = QStringLiteral("hp:") + id;
        pushEqToEngine();
        return true;
    }
    const audio::HeadphoneProfile* profile = audio::findHeadphoneProfile(id.toStdString());
    if (profile == nullptr) {
        return false;
    }
    *m_eqSettings = audio::toEqSettings(*profile);
    m_eqPreset = QStringLiteral("hp:") + id;
    pushEqToEngine();
    return true;
}

bool PlaybackController::importEqualizerApo(const QString& text) {
    const audio::EqSettings parsed = audio::parseEqualizerApo(text.toStdString());
    if (!parsed.enabled || parsed.bands.empty()) {
        return false;
    }
    *m_eqSettings = parsed;
    m_eqPreset = QStringLiteral("autoeq");
    pushEqToEngine();
    return true;
}

QString PlaybackController::exportEqualizerApo() const {
    QStringList lines;
    lines.append(QStringLiteral("Preamp: %1 dB").arg(m_eqSettings->preampDb, 0, 'f', 1));
    int index = 1;
    for (const audio::EqBand& b : m_eqSettings->bands) {
        if (!b.enabled) {
            continue;
        }
        QString typeStr = QStringLiteral("PK");
        switch (b.type) {
        case audio::FilterType::Peaking:
            typeStr = QStringLiteral("PK");
            break;
        case audio::FilterType::LowShelf:
            typeStr = QStringLiteral("LSC");
            break;
        case audio::FilterType::HighShelf:
            typeStr = QStringLiteral("HSC");
            break;
        case audio::FilterType::LowPass:
            typeStr = QStringLiteral("LP");
            break;
        case audio::FilterType::HighPass:
            typeStr = QStringLiteral("HP");
            break;
        case audio::FilterType::Notch:
            typeStr = QStringLiteral("NO");
            break;
        }
        lines.append(QStringLiteral("Filter %1: ON %2 Fc %3 Hz Gain %4 dB Q %5")
                         .arg(index++)
                         .arg(typeStr)
                         .arg(b.frequencyHz, 0, 'f', 1)
                         .arg(b.gainDb, 0, 'f', 1)
                         .arg(b.q, 0, 'f', 2));
    }
    return lines.join(QLatin1Char('\n'));
}

QVariantList PlaybackController::eqCurvePoints(int count) const {
    count = std::clamp(count, 8, 256);
    QVariantList points;
    points.reserve(count);
    constexpr double kMinLog = 1.3010299956639813; // log10(20)
    constexpr double kMaxLog = 4.3010299956639813; // log10(20000)
    for (int i = 0; i < count; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(count - 1);
        const double hz = std::pow(10.0, kMinLog + t * (kMaxLog - kMinLog));
        points.append(audio::ParametricEq::magnitudeDbAt(*m_eqSettings, 48000, hz));
    }
    return points;
}

void PlaybackController::setExclusiveMode(bool exclusive) {
    if (exclusive == m_exclusiveMode) {
        return;
    }
    m_exclusiveMode = exclusive;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/exclusive"), exclusive);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, exclusive] { e->setExclusiveMode(exclusive); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setBufferMs(int ms) {
    ms = std::clamp(ms, 15, 250);
    if (ms == m_bufferMs) {
        return;
    }
    m_bufferMs = ms;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/bufferMs"), ms);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, ms] { e->setBufferMilliseconds(ms); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setTargetSampleRate(int rate) {
    if (rate != 0 && rate != -2 && rate != 48000 && rate != 88200 && rate != 96000 && rate != 192000) {
        rate = 0;
    }
    if (rate == m_targetSampleRate) {
        return;
    }
    m_targetSampleRate = rate;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/targetSampleRate"), rate);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, rate] { e->setTargetSampleRate(rate); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setDsdMode(const QString& mode) {
    const QString norm =
        (mode == QStringLiteral("dsd64") || mode == QStringLiteral("dsd128")) ? mode : QStringLiteral("off");
    if (norm == m_dsdMode) {
        return;
    }
    m_dsdMode = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/dsdMode"), norm);
    QMetaObject::invokeMethod(m_engine, [e = m_engine, norm] { e->setDsdMode(norm); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setDitherMode(const QString& mode) {
    const QString norm =
        (mode == QStringLiteral("tpdf") || mode == QStringLiteral("shaped")) ? mode : QStringLiteral("off");
    if (norm == m_ditherMode) {
        return;
    }
    m_ditherMode = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/ditherMode"), norm);
    const int bits = m_ditherBits;
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, norm, bits] { e->setDither(norm, bits); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setDitherBits(int bits) {
    const int norm = (bits == 16 || bits == 24) ? bits : 0;
    if (norm == m_ditherBits) {
        return;
    }
    m_ditherBits = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/ditherBits"), norm);
    const QString mode = m_ditherMode;
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, mode, norm] { e->setDither(mode, norm); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setCrossfadeSeconds(double seconds) {
    const double clamped = std::clamp(seconds, 0.0, 8.0);
    const double norm = clamped < 0.05 ? 0.0 : std::round(clamped * 2.0) / 2.0;
    if (std::abs(norm - m_crossfadeSeconds) < 0.01 && !m_smartCrossfade) {
        return;
    }
    m_crossfadeSeconds = norm;
    m_smartCrossfade = false;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/crossfadeSeconds"), norm);
    settings.setValue(QStringLiteral("playback/smartCrossfade"), false);
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, norm] {
            e->setSmartCrossfade(false);
            e->setCrossfadeSeconds(norm);
        },
        Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setSmartCrossfade(bool enabled) {
    if (enabled == m_smartCrossfade) {
        return;
    }
    m_smartCrossfade = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/smartCrossfade"), enabled);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, enabled] { e->setSmartCrossfade(enabled); }, Qt::QueuedConnection);
    emit outputChanged();
}

bool PlaybackController::canWriteTags(const QString& rawPath) const {
    if (rawPath.trimmed().isEmpty()) {
        return false;
    }
    return audio::canWriteTagsToFile(std::filesystem::path(rawPath.toStdWString()));
}

bool PlaybackController::playTestSignal(const QString& kind) {
    audio::TestSignalKind sigKind = audio::TestSignalKind::Sine1k;
    const QByteArray keyUtf8 = kind.trimmed().toLower().toUtf8();
    if (!audio::parseTestSignalKind(
            std::string_view(keyUtf8.constData(), static_cast<std::size_t>(keyUtf8.size())), sigKind)) {
        return false;
    }
    const QString cacheDir = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
                                 .filePath(QStringLiteral("test_signals"));
    if (!QDir().mkpath(cacheDir)) {
        return false;
    }
    const QString filePath =
        QDir(cacheDir).filePath(QStringLiteral("cal_%1.wav").arg(QString::fromUtf8(keyUtf8)));
    if (!QFileInfo::exists(filePath)) {
        auto wr = audio::writeTestSignalWav(sigKind, std::filesystem::path(filePath.toStdWString()), 48000);
        if (!wr) {
            return false;
        }
    }

    QString title;
    switch (sigKind) {
    case audio::TestSignalKind::Sine1k:
        title = tr("Calibration · 1 kHz Reference Sine (-12 dBFS)");
        break;
    case audio::TestSignalKind::LeftRightCheck:
        title = tr("Calibration · Left / Right Channel Check");
        break;
    case audio::TestSignalKind::PolarityCheck:
        title = tr("Calibration · In-Phase / Inverted Polarity Check");
        break;
    case audio::TestSignalKind::PinkNoise:
        title = tr("Calibration · Pink Noise (-14 dBFS)");
        break;
    case audio::TestSignalKind::LogSweep:
        title = tr("Calibration · 20 Hz–20 kHz Log Sweep");
        break;
    }

    clearOnlinePlaybackState(/*emitExternal=*/true);
    m_queue.clear();
    m_queue.push_back({filePath, title, tr("Opus Audio Lab"), QUrl(), QString(), false, 0.0, -1.0, QString(),
                       0, QString()});
    std::vector<PlaybackEngine::QueueItem> items;
    items.push_back({filePath, 0.0, -1.0, QString(), 0.0, 5.0});
    const int generation = ++m_generation;
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, items = std::move(items), generation]() mutable {
            e->playQueue(std::move(items), 0, generation);
        },
        Qt::QueuedConnection);
    return true;
}

int PlaybackController::startAutoMix(LibraryModel* library, const QString& curve, int targetMinutes) {
    if (library == nullptr) {
        return 0;
    }
    const std::vector<LibraryModel::Entry> visible = library->visibleEntries();
    if (visible.empty()) {
        return 0;
    }
    std::vector<library::AutoMixCandidate> pool;
    pool.reserve(visible.size());
    const std::string activeKey = currentPath().isEmpty() ? std::string{} : normalizePathKey(currentPath());
    int seedPoolIdx = -1;
    for (std::size_t i = 0; i < visible.size(); ++i) {
        const LibraryModel::Entry& e = visible[i];
        library::AutoMixCandidate cand;
        cand.index = static_cast<int>(i);
        cand.bpm = e.bpm;
        cand.durationSeconds = e.duration;
        cand.rating = UserLibrary::trackRatingValue(e.path);
        cand.loved = UserLibrary::pathIsLoved(e.path);
        const QByteArray artistUtf8 = e.artist.trimmed().toLower().toUtf8();
        cand.artistKey.assign(artistUtf8.constData(), static_cast<std::size_t>(artistUtf8.size()));
        if (!activeKey.empty() && seedPoolIdx < 0 && normalizePathKey(e.path) == activeKey) {
            seedPoolIdx = static_cast<int>(i);
        }
        pool.push_back(std::move(cand));
    }

    library::AutoMixOptions opts;
    const QByteArray curveUtf8 = curve.trimmed().toLower().toUtf8();
    opts.curve = library::parseAutoMixCurve(
        std::string_view(curveUtf8.constData(), static_cast<std::size_t>(curveUtf8.size())));
    opts.targetMinutes = static_cast<double>(std::clamp(targetMinutes, 10, 120));
    opts.maxTracks = 24;
    opts.seedPoolIndex = seedPoolIdx;
    opts.rngSeed = QRandomGenerator::global()->generate64();

    const std::vector<int> chosen = library::planAutoMix(pool, opts);
    if (chosen.empty()) {
        return 0;
    }

    // Auto-Mix pairs naturally with beat-aware Smart Crossfade and linear playback of the planned curve.
    clearOnlinePlaybackState(/*emitExternal=*/true);
    setSmartCrossfade(true);
    if (m_state.shuffle) {
        setShuffle(false);
    }

    m_queue.clear();
    m_queue.reserve(chosen.size());
    std::vector<PlaybackEngine::QueueItem> items;
    items.reserve(chosen.size());
    for (const int idx : chosen) {
        const LibraryModel::Entry& e = visible[static_cast<std::size_t>(idx)];
        m_queue.push_back({e.path, e.title, e.artist, LibraryModel::artworkUrl(e), e.artwork,
                           e.embeddedArtwork, e.cueStart, e.cueEnd, e.videoPath, e.videoOffsetMs,
                           e.storyboardPath, e.duration, e.previewTimeMs});
        items.push_back({e.path, e.cueStart, e.cueEnd, e.album, e.bpm, e.duration});
    }
    const int generation = ++m_generation;
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, items = std::move(items), generation]() mutable {
            e->playQueue(std::move(items), 0, generation);
        },
        Qt::QueuedConnection);
    return static_cast<int>(chosen.size());
}

int PlaybackController::startDiscoveryShuffle(LibraryModel* library, int maxTracks) {
    if (library == nullptr || library->count() <= 0) {
        return 0;
    }
    const std::vector<LibraryModel::Entry> visible = library->visibleEntries();
    if (visible.empty()) {
        return 0;
    }
    const int cap = std::clamp(maxTracks, 1, 200);

    // Partition indices into unheard (0 plays) vs previously played (sorted by fewest plays).
    std::vector<int> unheard;
    std::vector<std::pair<int, int>> heard; // (playCount, index)
    unheard.reserve(visible.size());
    for (int i = 0; i < static_cast<int>(visible.size()); ++i) {
        const int plays = UserLibrary::trackPlayCountValue(visible[static_cast<std::size_t>(i)].path);
        if (plays == 0) {
            unheard.push_back(i);
        } else {
            heard.emplace_back(plays, i);
        }
    }

    std::mt19937_64 rng(freshSeed());
    std::shuffle(unheard.begin(), unheard.end(), rng);
    std::shuffle(heard.begin(), heard.end(), rng);
    std::stable_sort(heard.begin(), heard.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });

    std::vector<int> pool;
    pool.reserve(visible.size());
    pool.insert(pool.end(), unheard.begin(), unheard.end());
    for (const auto& [_, idx] : heard) {
        pool.push_back(idx);
    }

    // Select up to `cap` tracks while avoiding consecutive tracks from the exact same artist when possible.
    std::vector<int> chosen;
    chosen.reserve(static_cast<std::size_t>(std::min<int>(cap, static_cast<int>(pool.size()))));
    std::vector<bool> used(pool.size(), false);
    QString lastArtist;
    while (static_cast<int>(chosen.size()) < cap && chosen.size() < pool.size()) {
        std::size_t pick = pool.size();
        for (std::size_t j = 0; j < pool.size(); ++j) {
            if (used[j]) {
                continue;
            }
            const QString art = visible[static_cast<std::size_t>(pool[j])].artist.trimmed().toCaseFolded();
            if (lastArtist.isEmpty() || art.isEmpty() || art != lastArtist) {
                pick = j;
                break;
            }
            if (pick == pool.size()) {
                pick = j; // fallback if only the same artist remains
            }
        }
        if (pick == pool.size()) {
            break;
        }
        used[pick] = true;
        const int idx = pool[pick];
        chosen.push_back(idx);
        lastArtist = visible[static_cast<std::size_t>(idx)].artist.trimmed().toCaseFolded();
    }

    if (chosen.empty()) {
        return 0;
    }

    clearOnlinePlaybackState(/*emitExternal=*/true);
    setShuffle(false);
    m_queue.clear();
    m_queue.reserve(chosen.size());
    std::vector<PlaybackEngine::QueueItem> items;
    items.reserve(chosen.size());
    for (const int idx : chosen) {
        const LibraryModel::Entry& e = visible[static_cast<std::size_t>(idx)];
        m_queue.push_back({e.path, e.title, e.artist, LibraryModel::artworkUrl(e), e.artwork,
                           e.embeddedArtwork, e.cueStart, e.cueEnd, e.videoPath, e.videoOffsetMs,
                           e.storyboardPath, e.duration, e.previewTimeMs});
        items.push_back({e.path, e.cueStart, e.cueEnd, e.album, e.bpm, e.duration});
    }
    const int generation = ++m_generation;
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, items = std::move(items), generation]() mutable {
            e->playQueue(std::move(items), 0, generation);
        },
        Qt::QueuedConnection);
    return static_cast<int>(chosen.size());
}

QVariantMap PlaybackController::writeTagsToFile(const QString& rawPath, const QString& title,
                                                const QString& artist, const QString& album, double bpm) {
    if (rawPath.trimmed().isEmpty()) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), tr("No file path available.")}};
    }
    if (m_state.playing && !currentPath().isEmpty() &&
        normalizePathKey(currentPath()) == normalizePathKey(rawPath)) {
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error"),
                 tr("Switch to another track before writing tags directly to the currently playing file.")}};
    }
    audio::TagWriteRequest req;
    req.title = title.trimmed().toStdString();
    req.artist = artist.trimmed().toStdString();
    req.album = album.trimmed().toStdString();
    req.bpm = bpm > 0.0 ? bpm : 0.0;

    auto res = audio::writeTagsWithBackup(std::filesystem::path(rawPath.toStdWString()), req);
    if (!res) {
        return {{QStringLiteral("ok"), false},
                {QStringLiteral("error"), QString::fromStdString(res.error().message)}};
    }
    const QString backupName = QFileInfo(QString::fromStdWString(res->backupPath.wstring())).fileName();
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("backupFile"), backupName},
            {QStringLiteral("backupPath"), QString::fromStdWString(res->backupPath.wstring())},
            {QStringLiteral("updatedFields"), res->updatedFields}};
}

void PlaybackController::pushConvolverToEngine() {
    const audio::ConvolverSettings snapshot{m_convolverEnabled,
                                            m_convolverIrPath.isEmpty()
                                                ? std::filesystem::path()
                                                : std::filesystem::path(m_convolverIrPath.toStdWString()),
                                            m_convolverWetMix, 0.0};
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, snapshot] { e->setConvolver(snapshot); }, Qt::QueuedConnection);
}

QString PlaybackController::convolverIrName() const {
    return m_convolverIrPath.isEmpty() ? QString() : QFileInfo(m_convolverIrPath).fileName();
}

void PlaybackController::setConvolverEnabled(bool enabled) {
    if (enabled == m_convolverEnabled) {
        return;
    }
    m_convolverEnabled = enabled;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/convolverEnabled"), enabled);
    pushConvolverToEngine();
    emit convolverChanged();
}

void PlaybackController::setConvolverWetMix(double wetMix) {
    const double norm = std::round(std::clamp(wetMix, 0.0, 1.0) * 100.0) / 100.0;
    if (std::abs(norm - m_convolverWetMix) < 0.005) {
        return;
    }
    m_convolverWetMix = norm;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/convolverWetMix"), norm);
    pushConvolverToEngine();
    emit convolverChanged();
}

void PlaybackController::setConvolverIrUrl(const QUrl& fileUrl) {
    const QString local = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (local.isEmpty() || !QFileInfo::exists(local)) {
        return;
    }
    m_convolverIrPath = local;
    m_convolverEnabled = true;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/convolverIrPath"), local);
    settings.setValue(QStringLiteral("dsp/convolverEnabled"), true);
    pushConvolverToEngine();
    emit convolverChanged();
}

void PlaybackController::clearConvolverIr() {
    if (m_convolverIrPath.isEmpty() && !m_convolverEnabled) {
        return;
    }
    m_convolverIrPath.clear();
    m_convolverEnabled = false;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/convolverIrPath"), QString());
    settings.setValue(QStringLiteral("dsp/convolverEnabled"), false);
    pushConvolverToEngine();
    emit convolverChanged();
}

void PlaybackController::setOutputDeviceId(const QString& deviceId) {
    if (deviceId == m_outputDeviceId) {
        return;
    }
    m_outputDeviceId = deviceId;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/outputDeviceId"), deviceId);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, deviceId] { e->setOutputDeviceId(deviceId); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setDualOutputEnabled(bool enabled) {
    if (enabled == m_dualOutputEnabled) {
        return;
    }
    m_dualOutputEnabled = enabled;
    // Convenience: auto-pick the first available non-primary endpoint when turning dual output on
    // for the first time (preferring physical hardware over virtual streaming devices).
    if (m_dualOutputEnabled && m_secondaryOutputDeviceId.isEmpty() && !m_outputDevices.isEmpty()) {
        QString fallbackId;
        for (const QVariant& item : m_outputDevices) {
            const QVariantMap dev = item.toMap();
            const QString id = dev.value(QStringLiteral("id")).toString();
            const QString name = dev.value(QStringLiteral("name")).toString();
            const bool isPrimary = m_outputDeviceId.isEmpty()
                                       ? dev.value(QStringLiteral("isDefault")).toBool()
                                       : (id == m_outputDeviceId);
            if (id.isEmpty() || isPrimary) {
                continue;
            }
            if (fallbackId.isEmpty()) {
                fallbackId = id;
            }
            const bool looksVirtual = name.contains(QStringLiteral("Steam Streaming"), Qt::CaseInsensitive) ||
                                      name.contains(QStringLiteral("Virtual"), Qt::CaseInsensitive);
            if (!looksVirtual) {
                m_secondaryOutputDeviceId = id;
                break;
            }
        }
        if (m_secondaryOutputDeviceId.isEmpty()) {
            m_secondaryOutputDeviceId = fallbackId;
        }
    }
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/dualOutputEnabled"), m_dualOutputEnabled);
    settings.setValue(QStringLiteral("playback/secondaryDeviceId"), m_secondaryOutputDeviceId);
    const QString secId = m_dualOutputEnabled ? m_secondaryOutputDeviceId : QString();
    const double secGain = gainFor(m_secondaryVolume);
    const int secDelay = m_secondaryDelayMs;
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, secId, secGain, secDelay] { e->setDualOutput(secId, secGain, secDelay, true); },
        Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setSecondaryOutputDeviceId(const QString& deviceId) {
    if (deviceId == m_secondaryOutputDeviceId) {
        return;
    }
    m_secondaryOutputDeviceId = deviceId;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/secondaryDeviceId"), deviceId);
    if (m_dualOutputEnabled) {
        const double secGain = gainFor(m_secondaryVolume);
        const int secDelay = m_secondaryDelayMs;
        QMetaObject::invokeMethod(
            m_engine,
            [e = m_engine, deviceId, secGain, secDelay] {
                e->setDualOutput(deviceId, secGain, secDelay, true);
            },
            Qt::QueuedConnection);
    }
    emit outputChanged();
}

void PlaybackController::setSecondaryVolume(double volume) {
    const double clamped = std::clamp(volume, 0.0, 1.0);
    if (std::abs(clamped - m_secondaryVolume) < 1e-4) {
        return;
    }
    m_secondaryVolume = clamped;
    const double gain = gainFor(clamped);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, gain] { e->setSecondaryVolume(gain); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setSecondaryDelayMs(int delayMs) {
    const int clamped = std::clamp(delayMs, -50, 300);
    if (clamped == m_secondaryDelayMs) {
        return;
    }
    m_secondaryDelayMs = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("playback/secondaryDelayMs"), clamped);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, clamped] { e->setSecondaryDelayMs(clamped); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setReplayGainMode(const QString& mode) {
    const QString normalized =
        (mode == QStringLiteral("track") || mode == QStringLiteral("album")) ? mode : QStringLiteral("off");
    if (normalized == m_replayGainMode) {
        return;
    }
    m_replayGainMode = normalized;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/replayGainMode"), normalized);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, normalized] { e->setReplayGainMode(normalized); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setReplayGainTargetLufs(double lufs) {
    const double clamped = std::round(std::clamp(lufs, -23.0, -14.0));
    if (std::abs(clamped - m_replayGainTargetLufs) < 0.1) {
        return;
    }
    m_replayGainTargetLufs = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/replayGainTargetLufs"), clamped);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, clamped] { e->setReplayGainTargetLufs(clamped); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::setLimiterCeilingDb(double ceilingDb) {
    const double clamped = std::round(std::clamp(ceilingDb, -6.0, -0.05) * 10.0) / 10.0;
    if (std::abs(clamped - m_limiterCeilingDb) < 0.02) {
        return;
    }
    m_limiterCeilingDb = clamped;
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("dsp/limiterCeilingDb"), clamped);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, clamped] { e->setLimiterCeilingDb(clamped); }, Qt::QueuedConnection);
    emit outputChanged();
}

void PlaybackController::clearError() {
    if (m_state.error.isEmpty()) {
        return;
    }
    m_state.error.clear();
    emit stateChanged();
}

void PlaybackController::refreshOutputDevices() {
    const QPointer<PlaybackController> self(this);
    QMetaObject::invokeMethod(
        m_engine,
        [self] {
            const std::vector<audio::OutputDeviceInfo> devices = audio::AudioOutput::listDevices();
            QVariantList list;
            list.reserve(static_cast<qsizetype>(devices.size()));
            for (const audio::OutputDeviceInfo& dev : devices) {
                list.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(dev.id)},
                                        {QStringLiteral("name"), QString::fromStdString(dev.name)},
                                        {QStringLiteral("isDefault"), dev.isDefault}});
            }
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(
                self.data(),
                [self, list] {
                    if (!self) {
                        return;
                    }
                    auto containsDevice = [](const QVariantList& devs, const QString& id) {
                        for (const QVariant& item : devs) {
                            if (item.toMap().value(QStringLiteral("id")).toString() == id) {
                                return true;
                            }
                        }
                        return false;
                    };
                    const bool hadPrevList = !self->m_outputDevices.isEmpty();
                    const bool hadPinned = !self->m_outputDeviceId.isEmpty() &&
                                           containsDevice(self->m_outputDevices, self->m_outputDeviceId);
                    const bool hasPinned =
                        !self->m_outputDeviceId.isEmpty() && containsDevice(list, self->m_outputDeviceId);
                    const bool hadSecondary =
                        self->m_dualOutputEnabled && !self->m_secondaryOutputDeviceId.isEmpty() &&
                        containsDevice(self->m_outputDevices, self->m_secondaryOutputDeviceId);
                    const bool hasSecondary = self->m_dualOutputEnabled &&
                                              !self->m_secondaryOutputDeviceId.isEmpty() &&
                                              containsDevice(list, self->m_secondaryOutputDeviceId);
                    self->m_outputDevices = list;
                    emit self->outputChanged();
                    // Automatically reconnect mid-playback when a user-pinned USB DAC / headphone
                    // or secondary mirror device is unplugged or plugged back in.
                    const bool primaryChanged = !self->m_outputDeviceId.isEmpty() && hadPinned != hasPinned;
                    const bool secondaryChanged = self->m_dualOutputEnabled &&
                                                  !self->m_secondaryOutputDeviceId.isEmpty() &&
                                                  hadSecondary != hasSecondary;
                    if (hadPrevList && (primaryChanged || secondaryChanged) && self->hasTrack()) {
                        QMetaObject::invokeMethod(
                            self->m_engine, [e = self->m_engine] { e->reopenCurrentTrack(); },
                            Qt::QueuedConnection);
                    }
                },
                Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

void PlaybackController::restoreLastSession(LibraryModel* library) {
    if (m_sessionRestored || hasTrack() || m_lastTrackPath.isEmpty() || library == nullptr ||
        library->count() <= 0) {
        return;
    }
    const QString targetKey = QDir::fromNativeSeparators(m_lastTrackPath).trimmed().toCaseFolded();
    const std::vector<LibraryModel::Entry> visible = library->visibleEntries();
    int matchRow = -1;
    for (std::size_t i = 0; i < visible.size(); ++i) {
        if (QDir::fromNativeSeparators(visible[i].path).trimmed().toCaseFolded() == targetKey) {
            matchRow = static_cast<int>(i);
            break;
        }
    }
    m_sessionRestored = true;
    if (matchRow < 0) {
        return;
    }
    m_queue.clear();
    std::vector<PlaybackEngine::QueueItem> items;
    items.reserve(visible.size());
    for (const LibraryModel::Entry& e : visible) {
        m_queue.push_back({e.path, e.title, e.artist, LibraryModel::artworkUrl(e), e.artwork,
                           e.embeddedArtwork, e.cueStart, e.cueEnd, e.videoPath, e.videoOffsetMs,
                           e.storyboardPath, e.duration, e.previewTimeMs});
        items.push_back({e.path, e.cueStart, e.cueEnd, e.album, e.bpm, e.duration});
    }
    const int generation = ++m_generation;
    const double pos = m_lastPosition;
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, items = std::move(items), matchRow, pos, generation]() mutable {
            e->prepareQueue(std::move(items), matchRow, pos, generation);
        },
        Qt::QueuedConnection);
}

void PlaybackController::inspectFile(const QString& path, const QString& title, const QString& artist,
                                     const QString& album, const QString& source, const QString& mapper,
                                     double bpm) {
    const std::uint64_t gen = ++m_inspectGeneration;
    m_inspectedFile = QVariantMap{{QStringLiteral("path"), QDir::toNativeSeparators(path)},
                                  {QStringLiteral("rawPath"), path},
                                  {QStringLiteral("title"), title},
                                  {QStringLiteral("artist"), artist},
                                  {QStringLiteral("album"), album},
                                  {QStringLiteral("source"), source},
                                  {QStringLiteral("mapper"), mapper},
                                  {QStringLiteral("bpm"), bpm},
                                  {QStringLiteral("playCount"), UserLibrary::trackPlayCount(path)}};
    m_inspectingFile = true;
    m_analyzingInspectedLoudness = false;
    emit inspectedFileChanged();

    const std::filesystem::path fsPath(path.toStdWString());
    const std::string normKey = normalizePathKey(path);
    const std::filesystem::path dbPath = libraryDbPath();
    auto* thread = QThread::create([this, fsPath, normKey, dbPath, gen, base = m_inspectedFile]() mutable {
        if (auto info = audio::readFileInfo(fsPath)) {
            base.insert(QStringLiteral("codec"), QString::fromStdString(info->codec).toUpper());
            base.insert(QStringLiteral("sampleRate"), info->sampleRate);
            base.insert(QStringLiteral("channels"), info->channels);
            base.insert(QStringLiteral("bitsPerSample"), info->bitsPerSample);
            base.insert(QStringLiteral("bitRate"), static_cast<qint64>(info->bitRate));
            base.insert(QStringLiteral("duration"), info->durationSeconds);
            base.insert(QStringLiteral("fileSize"), static_cast<qint64>(info->fileSizeBytes));
            base.insert(QStringLiteral("lossless"), info->lossless);
            if (info->replayGain.trackGainDb) {
                base.insert(QStringLiteral("rgTrackGain"), *info->replayGain.trackGainDb);
            }
            if (info->replayGain.albumGainDb) {
                base.insert(QStringLiteral("rgAlbumGain"), *info->replayGain.albumGainDb);
            }
            if (info->replayGain.trackPeak) {
                base.insert(QStringLiteral("rgTrackPeak"), *info->replayGain.trackPeak);
            }
            QVariantList tagList;
            tagList.reserve(static_cast<qsizetype>(info->tags.size()));
            for (const auto& [k, v] : info->tags) {
                tagList.append(QVariantMap{{QStringLiteral("key"), QString::fromStdString(k)},
                                           {QStringLiteral("value"), QString::fromStdString(v)}});
            }
            base.insert(QStringLiteral("tags"), tagList);
        }
        if (auto db = library::LibraryDatabase::open(dbPath)) {
            if (auto cached = db->loadLoudness(normKey)) {
                base.insert(QStringLiteral("r128Lufs"), -18.0 - cached->gainDb);
                base.insert(QStringLiteral("r128GainDb"), cached->gainDb);
                base.insert(QStringLiteral("r128Peak"), cached->peak);
            }
        }
        QMetaObject::invokeMethod(
            this,
            [this, gen, base = std::move(base)]() mutable {
                if (gen != m_inspectGeneration) {
                    return;
                }
                m_inspectedFile = std::move(base);
                m_inspectingFile = false;
                emit inspectedFileChanged();
            },
            Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}

void PlaybackController::updateInspectedMetadata(const QString& path, const QString& title,
                                                 const QString& artist, const QString& album, double bpm) {
    const std::string target = normalizePathKey(path);
    if (normalizePathKey(m_inspectedFile.value(QStringLiteral("rawPath")).toString()) == target) {
        m_inspectedFile.insert(QStringLiteral("title"), title);
        m_inspectedFile.insert(QStringLiteral("artist"), artist);
        m_inspectedFile.insert(QStringLiteral("album"), album);
        m_inspectedFile.insert(QStringLiteral("bpm"), bpm);
        emit inspectedFileChanged();
    }
    bool queueMutated = false;
    for (Track& qt : m_queue) {
        if (normalizePathKey(qt.path) == target) {
            qt.title = title;
            qt.artist = artist;
            queueMutated = true;
        }
    }
    if (const Track* cur = current(); cur != nullptr && normalizePathKey(cur->path) == target) {
        emit trackChanged();
    }
    if (queueMutated) {
        emit upNextChanged();
    }
}

void PlaybackController::updateTrackArtwork(const QString& path, const QString& artworkFile, bool embedded) {
    const std::string target = normalizePathKey(path);
    if (target.empty()) {
        return;
    }
    LibraryModel::Entry tmp;
    tmp.artwork = artworkFile.trimmed();
    tmp.embeddedArtwork = embedded;
    const QUrl url = LibraryModel::artworkUrl(tmp);

    bool queueMutated = false;
    for (Track& qt : m_queue) {
        if (normalizePathKey(qt.path) == target) {
            qt.artwork = url;
            qt.artworkFile = tmp.artwork;
            qt.artworkEmbedded = embedded;
            queueMutated = true;
        }
    }
    if (const Track* cur = current(); cur != nullptr && normalizePathKey(cur->path) == target) {
        emit trackChanged();
        updateCoverAccentAsync();
    }
    if (queueMutated) {
        emit upNextChanged();
    }
}

void PlaybackController::analyzeInspectedLoudness() {
    if (m_analyzingInspectedLoudness) {
        return;
    }
    const QString rawPath = m_inspectedFile.value(QStringLiteral("rawPath")).toString();
    if (rawPath.isEmpty()) {
        return;
    }
    const std::uint64_t gen = m_inspectGeneration;
    m_analyzingInspectedLoudness = true;
    emit inspectedFileChanged();

    const std::filesystem::path fsPath(rawPath.toStdWString());
    const std::string normKey = normalizePathKey(rawPath);
    const std::filesystem::path dbPath = libraryDbPath();
    auto* thread = QThread::create([this, fsPath, normKey, dbPath, gen]() {
        audio::AudioQualityReport report;
        QString spectrogramDataUri;
        bool ok = false;
        if (auto res = audio::AudioMetricsAnalyzer::analyzeFile(fsPath); res && res->valid) {
            report = *res;
            ok = true;
            if (report.spectrogramWidth > 0 && report.spectrogramHeight > 0 &&
                report.spectrogram.size() ==
                    static_cast<std::size_t>(report.spectrogramWidth * report.spectrogramHeight)) {
                // Perceptually uniform Inferno-inspired 5-stop colormap for acoustic readability.
                static constexpr std::array<std::array<int, 3>, 5> kStops = {{
                    {8, 8, 14},      // -96 dB noise floor
                    {59, 15, 112},   // -73 dB deep violet
                    {181, 54, 122},  // -51 dB magenta
                    {251, 136, 97},  // -28 dB warm orange
                    {252, 253, 191}, // -6 dB peak yellow-white
                }};
                QImage img(report.spectrogramWidth, report.spectrogramHeight, QImage::Format_RGB32);
                for (int y = 0; y < report.spectrogramHeight; ++y) {
                    auto* scan = reinterpret_cast<QRgb*>(img.scanLine(y));
                    const std::size_t rowOff = static_cast<std::size_t>(y * report.spectrogramWidth);
                    for (int x = 0; x < report.spectrogramWidth; ++x) {
                        const double t = static_cast<double>(report.spectrogram[rowOff + x]) / 255.0 * 4.0;
                        const int idx = std::clamp(static_cast<int>(t), 0, 3);
                        const double frac = t - static_cast<double>(idx);
                        const auto& c0 = kStops[static_cast<std::size_t>(idx)];
                        const auto& c1 = kStops[static_cast<std::size_t>(idx + 1)];
                        const int r = static_cast<int>(c0[0] + (c1[0] - c0[0]) * frac);
                        const int g = static_cast<int>(c0[1] + (c1[1] - c0[1]) * frac);
                        const int b = static_cast<int>(c0[2] + (c1[2] - c0[2]) * frac);
                        scan[x] = qRgb(r, g, b);
                    }
                }
                QByteArray pngBytes;
                QBuffer buf(&pngBytes);
                if (buf.open(QIODevice::WriteOnly) && img.save(&buf, "PNG")) {
                    spectrogramDataUri =
                        QStringLiteral("data:image/png;base64,") + QString::fromLatin1(pngBytes.toBase64());
                }
            }
            if (report.loudness.valid) {
                std::error_code ec;
                const auto ftime = std::filesystem::last_write_time(fsPath, ec);
                const auto mtime = ec ? std::int64_t{0} : ftime.time_since_epoch().count();
                const auto fsize = static_cast<std::int64_t>(std::filesystem::file_size(fsPath, ec));
                if (auto db = library::LibraryDatabase::open(dbPath)) {
                    (void)db->saveLoudness(normKey, {mtime, ec ? 0 : fsize, report.loudness.replayGainDb,
                                                     report.loudness.samplePeak});
                }
            }
        }
        QMetaObject::invokeMethod(
            this,
            [this, gen, ok, report = std::move(report), spectrogramDataUri]() {
                if (gen != m_inspectGeneration) {
                    return;
                }
                m_analyzingInspectedLoudness = false;
                if (ok) {
                    if (report.loudness.valid) {
                        m_inspectedFile.insert(QStringLiteral("r128Lufs"), report.loudness.integratedLufs);
                        m_inspectedFile.insert(QStringLiteral("r128GainDb"), report.loudness.replayGainDb);
                        m_inspectedFile.insert(QStringLiteral("r128Peak"), report.loudness.samplePeak);
                    }
                    m_inspectedFile.insert(QStringLiteral("truePeakDbtp"), report.truePeakDbtp);
                    m_inspectedFile.insert(QStringLiteral("dynamicRangeDb"), report.dynamicRangeDb);
                    m_inspectedFile.insert(QStringLiteral("dynamicRangeScore"), report.dynamicRangeScore);
                    m_inspectedFile.insert(QStringLiteral("clippedSamples"),
                                           static_cast<qint64>(report.clippedSamples));
                    m_inspectedFile.insert(QStringLiteral("spectralCutoffHz"), report.spectralCutoffHz);
                    m_inspectedFile.insert(QStringLiteral("brickwallCutoff"), report.brickwallCutoff);
                    if (!spectrogramDataUri.isEmpty()) {
                        m_inspectedFile.insert(QStringLiteral("spectrogramUrl"), spectrogramDataUri);
                        m_inspectedFile.insert(QStringLiteral("nyquistKhz"),
                                               static_cast<double>(report.sampleRate) / 2000.0);
                    }
                    QString md5Tag;
                    if (report.flacMd5Status == audio::FlacMd5Status::Verified) {
                        md5Tag = QStringLiteral("verified");
                    } else if (report.flacMd5Status == audio::FlacMd5Status::Mismatch) {
                        md5Tag = QStringLiteral("mismatch");
                    } else if (report.flacMd5Status == audio::FlacMd5Status::Unset) {
                        md5Tag = QStringLiteral("unset");
                    }
                    m_inspectedFile.insert(QStringLiteral("flacMd5"), md5Tag);
                    m_inspectedFile.insert(QStringLiteral("hdcdDetected"), report.hdcdDetected);
                    m_inspectedFile.insert(QStringLiteral("hdcdPeakExtend"), report.hdcdPeakExtend);
                    m_inspectedFile.insert(QStringLiteral("hdcdLle"), report.hdcdLle);
                }
                emit inspectedFileChanged();
            },
            Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}

void PlaybackController::showInExplorer(const QString& path) {
    if (path.isEmpty()) {
        return;
    }
    QString cleanPath = path.trimmed();
    if (cleanPath.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive)) {
        cleanPath = QUrl(cleanPath).toLocalFile();
    }
    const QFileInfo fi(cleanPath);
    const QString targetPath = fi.exists() ? fi.absoluteFilePath() : fi.absolutePath();
    if (targetPath.isEmpty()) {
        return;
    }
#ifdef _WIN32
    // Use native Shell API instead of `explorer.exe /select, <path>`: avoids explorer's brittle
    // command-line parser falling back to Desktop on spaces, commas, brackets or Unicode paths.
    const std::wstring wTarget = QDir::toNativeSeparators(targetPath).toStdWString();
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool opened = false;
    if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(wTarget.c_str()); pidl != nullptr) {
        opened = SUCCEEDED(SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0));
        ILFree(pidl);
    }
    if (coHr == S_OK || coHr == S_FALSE) {
        CoUninitialize();
    }
    if (opened) {
        return;
    }
#endif
    const QString fallbackDir = fi.isDir() ? targetPath : fi.absolutePath();
    if (!fallbackDir.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(fallbackDir));
    }
}

void PlaybackController::setShuffle(bool shuffle) {
    if (shuffle == m_state.shuffle) {
        return;
    }
    m_state.shuffle = shuffle; // shown at once; the engine confirms with its next snapshot
    const std::uint64_t seed = freshSeed();
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, shuffle, seed] { e->setShuffle(shuffle, seed); }, Qt::QueuedConnection);
    emit modesChanged();
}

void PlaybackController::setRepeatMode(int mode) {
    mode = std::clamp(mode, 0, 2);
    if (mode == m_state.repeat) {
        return;
    }
    m_state.repeat = mode;
    QMetaObject::invokeMethod(m_engine, [e = m_engine, mode] { e->setRepeat(mode); }, Qt::QueuedConnection);
    emit modesChanged();
}

void PlaybackController::clearOnlinePlaybackState(bool emitExternal) {
    resetStreamOpenCancel();
    m_deferredOnlineTrack = false;
    m_deferredOnlineResolving = false;
    m_deferredOnlinePosition = 0.0;
    m_pendingSeekOnStreamReady = -1.0;
    m_pendingSeekGeneration = -1;
    m_buffering = false;
    m_sourcePlatform.clear();
    m_isOnlineStreamCached = false;
    m_onlineMvTrackPath.clear();
    m_onlineMvPath.clear();
    if (emitExternal) {
        emit externalPlaybackStarted(false);
    }
}

void PlaybackController::playFromLibrary(LibraryModel* library, int row) {
    if (library == nullptr || row < 0 || row >= library->count()) {
        return;
    }
    const std::vector<LibraryModel::Entry> visible = library->visibleEntries();
    if (row >= static_cast<int>(visible.size()) || visible[static_cast<std::size_t>(row)].path.startsWith(
                                                       QLatin1String("online://"), Qt::CaseInsensitive)) {
        return;
    }
    clearOnlinePlaybackState(/*emitExternal=*/true);
    m_queue.clear();
    std::vector<PlaybackEngine::QueueItem> items;
    int mappedRow = -1;
    for (int i = 0; i < static_cast<int>(visible.size()); ++i) {
        const LibraryModel::Entry& e = visible[static_cast<std::size_t>(i)];
        if (e.path.startsWith(QLatin1String("online://"), Qt::CaseInsensitive)) {
            continue;
        }
        if (i == row) {
            mappedRow = static_cast<int>(items.size());
        }
        m_queue.push_back({e.path, e.title, e.artist, LibraryModel::artworkUrl(e), e.artwork,
                           e.embeddedArtwork, e.cueStart, e.cueEnd, e.videoPath, e.videoOffsetMs,
                           e.storyboardPath, e.duration, e.previewTimeMs});
        items.push_back({e.path, e.cueStart, e.cueEnd, e.album, e.bpm, e.duration});
    }
    if (items.empty() || mappedRow < 0) {
        return;
    }
    const int generation = ++m_generation;
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, items = std::move(items), mappedRow, generation]() mutable {
            e->playQueue(std::move(items), mappedRow, generation);
        },
        Qt::QueuedConnection);
}

void PlaybackController::playShuffledFromLibrary(LibraryModel* library) {
    if (library == nullptr || library->count() <= 0) {
        return;
    }
    const std::vector<LibraryModel::Entry> visible = library->visibleEntries();
    std::vector<int> localRows;
    localRows.reserve(visible.size());
    for (int i = 0; i < static_cast<int>(visible.size()); ++i) {
        if (!visible[static_cast<std::size_t>(i)].path.startsWith(QLatin1String("online://"),
                                                                  Qt::CaseInsensitive)) {
            localRows.push_back(i);
        }
    }
    if (localRows.empty()) {
        return;
    }
    setShuffle(true);
    const int row = localRows[static_cast<std::size_t>(
        QRandomGenerator::global()->bounded(static_cast<int>(localRows.size())))];
    playFromLibrary(library, row);
}

void PlaybackController::playRandomTrackFromLibrary(LibraryModel* library) {
    if (library == nullptr || library->count() <= 0) {
        return;
    }
    const std::vector<LibraryModel::Entry> visible = library->visibleEntries();
    std::vector<int> localRows;
    localRows.reserve(visible.size());
    for (int i = 0; i < static_cast<int>(visible.size()); ++i) {
        if (!visible[static_cast<std::size_t>(i)].path.startsWith(QLatin1String("online://"),
                                                                  Qt::CaseInsensitive)) {
            localRows.push_back(i);
        }
    }
    if (localRows.empty()) {
        return;
    }
    const int row = localRows[static_cast<std::size_t>(
        QRandomGenerator::global()->bounded(static_cast<int>(localRows.size())))];
    playFromLibrary(library, row);
}

void PlaybackController::playRadioStream(const QString& url, const QString& stationName, const QString& genre,
                                         const QString& proxyUrl) {
    const QString displayArtist = genre.trimmed().isEmpty() ? tr("Internet Radio") : genre.trimmed();
    playOnlineTrack(url, stationName, displayArtist, {}, 0.0, proxyUrl, 0.0, {}, {}, tr("Radio"),
                    /*isLiveHint=*/true, /*isPluginManaged=*/false);
}

void PlaybackController::playOnlineTrack(const QString& url, const QString& title, const QString& artist,
                                         const QString& coverUrl, double durationSec, const QString& proxyUrl,
                                         double hintBpm, const QString& album,
                                         const QVariantMap& streamHeaders, const QString& sourcePlatform,
                                         bool isLiveHint, bool isPluginManaged, double startPosition) {
    const QString cleanedUrl = url.trimmed();
    if (!cleanedUrl.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
        !cleanedUrl.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        return;
    }
    m_deferredOnlineTrack = false;
    m_deferredOnlineResolving = false;
    m_deferredOnlinePosition = 0.0;
    m_onlineMvTrackPath.clear();
    m_onlineMvPath.clear();
    if (!isPluginManaged) {
        m_canonicalOnlineTrackKey.clear();
        emit externalPlaybackStarted(false);
    }
    const QString displayTitle = title.trimmed().isEmpty() ? cleanedUrl : title.trimmed();
    const QString displayArtist = artist.trimmed();
    const QString cleanedCover = coverUrl.trimmed();
    const QUrl artUrl = (cleanedCover.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
                         cleanedCover.startsWith(QLatin1String("https://"), Qt::CaseInsensitive))
                            ? QUrl(cleanedCover)
                            : QUrl();

    const double cleanDur = std::max(0.0, durationSec);
    const double cleanBpm = (std::isfinite(hintBpm) && hintBpm >= 40.0 && hintBpm <= 300.0) ? hintBpm : 0.0;
    m_queue.clear();
    m_queue.push_back({cleanedUrl,
                       displayTitle,
                       displayArtist,
                       artUrl,
                       QString(),
                       false,
                       0.0,
                       -1.0,
                       {},
                       0,
                       {},
                       cleanDur,
                       -1,
                       cleanBpm,
                       album.trimmed()});
    std::vector<PlaybackEngine::QueueItem> items;
    items.push_back({cleanedUrl, 0.0, -1.0, album.trimmed(), cleanBpm, cleanDur});

    const int generation = ++m_generation;
    m_pendingLocalSteps.store(0, std::memory_order_release);
    auto openCancel = resetStreamOpenCancel();
    const QString proxy = proxyUrl.trimmed();
    m_streamHttpProxyUrl = proxy;

    std::vector<std::pair<std::string, std::string>> headersVec;
    headersVec.reserve(static_cast<std::size_t>(streamHeaders.size()));
    for (auto it = streamHeaders.constBegin(); it != streamHeaders.constEnd(); ++it) {
        const QString k = it.key().trimmed();
        const QString v = it.value().toString().trimmed();
        if (!k.isEmpty() && !v.isEmpty()) {
            headersVec.emplace_back(k.toStdString(), v.toStdString());
        }
    }

    // Immediately commit the new online track's metadata (title, artist, cover, BPM/beat grid)
    // to UI state so artwork, labels, and Beat Orb stay 100% in lockstep while FFmpeg opens.
    m_state.generation = generation;
    m_state.index = 0;
    m_state.position = (startPosition > 0.5 && !isLiveHint) ? startPosition : 0.0;
    m_pendingSeekOnStreamReady = (startPosition > 0.5 && !isLiveHint) ? startPosition : -1.0;
    m_pendingSeekGeneration = (startPosition > 0.5 && !isLiveHint) ? generation : -1;
    m_state.duration = cleanDur;
    m_state.liveStream = isLiveHint;
    m_state.formatText.clear();
    m_state.error.clear();
    m_state.liveStreamTitle.clear();
    m_buffering = true;
    m_sourcePlatform = sourcePlatform.trimmed();
    m_isOnlineStreamCached = false;
    m_trackWaveform.clear();
    clearLoop();
    updateCoverAccentAsync();
    updateKiaiIntervalsAsync(/*emitCompanionTrackChanged=*/false);
    updateTrackWaveformAsync();
    emit trackWaveformChanged();
    emit trackChanged();
    emit stateChanged();
    emit upNextChanged();

    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, items = std::move(items), generation, proxy, headersVec = std::move(headersVec),
         isLiveHint, openCancel = std::move(openCancel)]() mutable {
            e->setStreamConfig(proxy, std::move(headersVec), isLiveHint, std::move(openCancel));
            e->playQueue(std::move(items), 0, generation);
        },
        Qt::QueuedConnection);
}

void PlaybackController::playLocalTrackInCloudQueue(LibraryModel* library, const QString& localPath,
                                                    const QString& fallbackTitle,
                                                    const QString& fallbackArtist,
                                                    const QString& fallbackCoverUrl, double fallbackDuration,
                                                    const QString& fallbackAlbum,
                                                    const QString& sourcePlatform, bool fromStreamCache,
                                                    double startPosition, bool startPaused) {
    const QString cleaned = localPath.trimmed();
    if (cleaned.isEmpty()) {
        return;
    }
    m_deferredOnlineTrack = false;
    m_deferredOnlineResolving = false;
    m_onlineMvTrackPath.clear();
    m_onlineMvPath.clear();
    m_deferredOnlinePosition = 0.0;
    m_pendingSeekOnStreamReady = -1.0;
    const QString normTarget = QDir::fromNativeSeparators(cleaned).toCaseFolded();
    const QString cleanedFallbackCov = fallbackCoverUrl.trimmed();
    const QUrl fallbackArtUrl =
        (cleanedFallbackCov.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
         cleanedFallbackCov.startsWith(QLatin1String("https://"), Qt::CaseInsensitive))
            ? QUrl(cleanedFallbackCov)
            : QUrl();

    m_queue.clear();
    std::vector<PlaybackEngine::QueueItem> items;
    double initialDuration = std::max(0.0, fallbackDuration);

    if (library != nullptr) {
        const auto& all = library->entries();
        for (const LibraryModel::Entry& e : all) {
            if (QDir::fromNativeSeparators(e.path).toCaseFolded() == normTarget) {
                QUrl artUrl = LibraryModel::artworkUrl(e);
                if (!artUrl.isValid() || artUrl.isEmpty()) {
                    artUrl = fallbackArtUrl;
                }
                const QString title = !e.title.trimmed().isEmpty() ? e.title : fallbackTitle.trimmed();
                const QString artist = !e.artist.trimmed().isEmpty() ? e.artist : fallbackArtist.trimmed();
                const QString album = !e.album.trimmed().isEmpty() ? e.album : fallbackAlbum.trimmed();
                const double dur = e.duration > 0.0 ? e.duration : initialDuration;
                m_queue.push_back({e.path, title, artist, artUrl, e.artwork, e.embeddedArtwork, e.cueStart,
                                   e.cueEnd, e.videoPath, e.videoOffsetMs, e.storyboardPath, dur,
                                   e.previewTimeMs, e.bpm, album});
                items.push_back({e.path, e.cueStart, e.cueEnd, album, e.bpm, dur});
                initialDuration = dur;
                break;
            }
        }
    }
    if (m_queue.empty()) {
        const QFileInfo fi(cleaned);
        const QString title =
            !fallbackTitle.trimmed().isEmpty() ? fallbackTitle.trimmed() : fi.completeBaseName();
        m_queue.push_back({cleaned,
                           title,
                           fallbackArtist.trimmed(),
                           fallbackArtUrl,
                           QString(),
                           false,
                           0.0,
                           -1.0,
                           {},
                           0,
                           {},
                           initialDuration,
                           -1,
                           0.0,
                           fallbackAlbum.trimmed()});
        items.push_back({cleaned, 0.0, -1.0, fallbackAlbum.trimmed(), 0.0, initialDuration});
    }

    const int generation = ++m_generation;
    m_pendingLocalSteps.store(0, std::memory_order_release);
    resetStreamOpenCancel();
    const double safePos = std::max(0.0, startPosition);
    m_state.generation = generation;
    m_state.index = 0;
    m_state.position = safePos;
    m_state.duration = initialDuration;
    m_state.playing = false;
    m_state.liveStream = false;
    m_state.formatText.clear();
    m_state.error.clear();
    m_state.liveStreamTitle.clear();
    m_buffering = false;
    m_sourcePlatform = sourcePlatform.trimmed();
    m_isOnlineStreamCached = fromStreamCache;
    if (startPaused) {
        m_sessionRestored = true;
    }
    m_trackWaveform.clear();
    clearLoop();
    updateCoverAccentAsync();
    updateKiaiIntervalsAsync(/*emitCompanionTrackChanged=*/false);
    updateTrackWaveformAsync();
    emit trackWaveformChanged();
    emit trackChanged();
    emit stateChanged();
    emit upNextChanged();

    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, items = std::move(items), generation, safePos, startPaused]() mutable {
            if (startPaused) {
                e->prepareQueue(std::move(items), 0, safePos, generation);
            } else {
                e->playQueue(std::move(items), 0, generation);
                if (safePos > 0.5) {
                    e->seek(safePos, generation, 0);
                }
            }
        },
        Qt::QueuedConnection);
}

void PlaybackController::prepareDeferredOnlineTrack(const QString& trackKey, const QString& title,
                                                    const QString& artist, const QString& coverUrl,
                                                    double durationSec, double positionSec,
                                                    const QString& album, const QString& sourcePlatform) {
    const QString displayTitle = title.trimmed();
    if (displayTitle.isEmpty()) {
        return;
    }
    const QString cleanedCover = coverUrl.trimmed();
    const QUrl artUrl = (cleanedCover.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
                         cleanedCover.startsWith(QLatin1String("https://"), Qt::CaseInsensitive))
                            ? QUrl(cleanedCover)
                            : QUrl();
    const double cleanDur = std::max(0.0, durationSec);
    double safePos = std::max(0.0, positionSec);
    if (cleanDur > 0.5 && safePos > cleanDur) {
        safePos = cleanDur;
    }
    m_queue.clear();
    m_queue.push_back({trackKey.trimmed(),
                       displayTitle,
                       artist.trimmed(),
                       artUrl,
                       QString(),
                       false,
                       0.0,
                       -1.0,
                       {},
                       0,
                       {},
                       cleanDur,
                       -1,
                       0.0,
                       album.trimmed()});
    const int generation = ++m_generation;
    m_pendingLocalSteps.store(0, std::memory_order_release);
    resetStreamOpenCancel();
    const bool prevShuffle = m_state.shuffle;
    const int prevRepeat = m_state.repeat;
    m_deferredOnlineTrack = true;
    m_deferredOnlineResolving = false;
    m_deferredOnlinePosition = safePos;
    m_pendingSeekOnStreamReady = -1.0;
    m_pendingSeekGeneration = -1;
    m_onlineMvTrackPath.clear();
    m_onlineMvPath.clear();
    m_sessionRestored = true;
    m_state = State{};
    m_state.shuffle = prevShuffle;
    m_state.repeat = prevRepeat;
    m_state.generation = generation;
    m_state.index = 0;
    m_state.position = safePos;
    m_state.duration = cleanDur;
    m_state.playing = false;
    m_buffering = false;
    m_sourcePlatform = sourcePlatform.trimmed();
    m_isOnlineStreamCached = false;
    m_trackWaveform.clear();
    clearLoop();
    updateCoverAccentAsync();
    emit trackWaveformChanged();
    emit trackChanged();
    emit stateChanged();
    emit positionChanged();
    emit upNextChanged();
}

void PlaybackController::onOnlineStreamCached(const QString& localPath) {
    const Track* cur = current();
    const QString trimmed = localPath.trimmed();
    if (cur == nullptr || trimmed.isEmpty() || !QFileInfo::exists(trimmed)) {
        return;
    }
    if (!m_isOnlineStreamCached) {
        m_isOnlineStreamCached = true;
        emit trackChanged();
    }
    loadWaveformFromLocalFile(trimmed);
    // Run beat-grid estimation from the freshly cached local SSD file (zero extra HTTP traffic)
    // when the online track doesn't already have an analyzed/authored beat grid.
    if (m_beatTimingPoints.isEmpty() && !m_state.liveStream) {
        const std::uint64_t gen = ++m_kiaiGeneration;
        if (m_beatTimingCancel) {
            m_beatTimingCancel->store(true, std::memory_order_relaxed);
        }
        auto cancel = std::make_shared<std::atomic_bool>(false);
        m_beatTimingCancel = cancel;
        const std::filesystem::path fsPath(trimmed.toStdWString());
        const double hintBpm = cur->hintBpm;
        const QString curPath = cur->path;
        const QPointer<PlaybackController> self(this);
        QThreadPool::globalInstance()->start([self, gen, cancel, fsPath, hintBpm, curPath] {
            const auto grid = audio::estimateBeatGrid(fsPath, 0.0, -1.0, cancel.get(), {}, hintBpm);
            if (!self || !grid || grid->beatLengthMs < 200.0 || grid->beatLengthMs > 1350.0 ||
                grid->confidence < 0.08) {
                return;
            }
            QVariantList beatPoints;
            if (!grid->segments.empty()) {
                beatPoints.reserve(static_cast<qsizetype>(grid->segments.size()));
                for (const auto& seg : grid->segments) {
                    beatPoints.append(QVariantMap{{QStringLiteral("timeMs"), seg.timeMs},
                                                  {QStringLiteral("beatLengthMs"), seg.beatLengthMs},
                                                  {QStringLiteral("meter"), seg.meter}});
                }
            } else {
                beatPoints.append(QVariantMap{{QStringLiteral("timeMs"), grid->offsetMs},
                                              {QStringLiteral("beatLengthMs"), grid->beatLengthMs},
                                              {QStringLiteral("meter"), 4}});
            }
            QMetaObject::invokeMethod(
                self.data(),
                [self, gen, curPath, beatPoints = std::move(beatPoints)]() mutable {
                    if (!self || gen != self->m_kiaiGeneration || self->currentPath() != curPath) {
                        return;
                    }
                    self->m_beatTimingPoints = std::move(beatPoints);
                    emit self->beatTimingPointsChanged();
                },
                Qt::QueuedConnection);
        });
    }
}

int PlaybackController::playDroppedUrls(const QList<QUrl>& urls, LibraryModel* library, bool enqueueOnly) {
    static const QSet<QString> kAudioExts = {
        QStringLiteral("mp3"),  QStringLiteral("flac"), QStringLiteral("wav"),  QStringLiteral("ogg"),
        QStringLiteral("opus"), QStringLiteral("m4a"),  QStringLiteral("aac"),  QStringLiteral("wma"),
        QStringLiteral("wv"),   QStringLiteral("ape"),  QStringLiteral("aiff"), QStringLiteral("aif"),
        QStringLiteral("tta"),  QStringLiteral("mpc"),  QStringLiteral("dsf"),  QStringLiteral("dff"),
    };
    constexpr int kMaxDroppedTracks = 500;

    QStringList audioPaths;
    auto collectFile = [&](const QFileInfo& fi) {
        if (audioPaths.size() >= kMaxDroppedTracks) {
            return;
        }
        if (!fi.isFile()) {
            return;
        }
        const QString suffix = fi.suffix().toLower();
        if (kAudioExts.contains(suffix) ||
            audio::ContainerPluginRegistry::instance().hasExtension("." + suffix.toStdString())) {
            audioPaths.append(QDir::fromNativeSeparators(fi.absoluteFilePath()));
        }
    };

    for (const QUrl& url : urls) {
        const QString local = url.isLocalFile() ? url.toLocalFile() : url.toString();
        if (local.isEmpty()) {
            continue;
        }
        const QFileInfo info(local);
        if (info.isDir()) {
            QDirIterator it(info.absoluteFilePath(), QDir::Files | QDir::NoDotAndDotDot,
                            QDirIterator::Subdirectories);
            while (it.hasNext() && audioPaths.size() < kMaxDroppedTracks) {
                it.next();
                collectFile(it.fileInfo());
            }
        } else {
            collectFile(info);
        }
    }
    if (audioPaths.isEmpty()) {
        return 0;
    }

    QHash<QString, const LibraryModel::Entry*> byPath;
    if (library != nullptr) {
        const auto& all = library->entries();
        byPath.reserve(static_cast<int>(all.size()));
        for (const LibraryModel::Entry& e : all) {
            byPath.insert(QDir::fromNativeSeparators(e.path).toCaseFolded(), &e);
        }
    }

    std::vector<Track> tracks;
    std::vector<PlaybackEngine::QueueItem> items;
    tracks.reserve(static_cast<std::size_t>(audioPaths.size()));
    items.reserve(static_cast<std::size_t>(audioPaths.size()));
    for (const QString& p : audioPaths) {
        const auto it = byPath.constFind(p.toCaseFolded());
        if (it != byPath.constEnd()) {
            const LibraryModel::Entry& e = *it.value();
            tracks.push_back({e.path, e.title, e.artist, LibraryModel::artworkUrl(e), e.artwork,
                              e.embeddedArtwork, e.cueStart, e.cueEnd, e.videoPath, e.videoOffsetMs,
                              e.storyboardPath, e.duration, e.previewTimeMs});
            items.push_back({e.path, e.cueStart, e.cueEnd, e.album, e.bpm, e.duration});
        } else {
            const QFileInfo fi(p);
            LibraryModel::Entry tmp;
            tmp.artwork = p;
            tmp.embeddedArtwork = true;
            tracks.push_back({p,
                              fi.completeBaseName(),
                              QString(),
                              LibraryModel::artworkUrl(tmp),
                              p,
                              true,
                              0.0,
                              -1.0,
                              {},
                              0,
                              {}});
            items.push_back({p, 0.0, -1.0});
        }
    }

    const int count = static_cast<int>(tracks.size());
    if (enqueueOnly && hasTrack()) {
        m_queue.reserve(m_queue.size() + tracks.size());
        for (auto& track : tracks) {
            m_queue.push_back(std::move(track));
        }
        QMetaObject::invokeMethod(
            m_engine,
            [e = m_engine, items = std::move(items)]() mutable { e->appendTracks(std::move(items)); },
            Qt::QueuedConnection);
        return count;
    }

    clearOnlinePlaybackState(/*emitExternal=*/true);
    m_queue = std::move(tracks);
    const int generation = ++m_generation;
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, items = std::move(items), generation]() mutable {
            e->playQueue(std::move(items), 0, generation);
        },
        Qt::QueuedConnection);
    return count;
}

void PlaybackController::playLibraryEntry(LibraryModel* library, int entryIndex) {
    if (library == nullptr) {
        return;
    }
    const auto& all = library->entries();
    if (entryIndex < 0 || entryIndex >= static_cast<int>(all.size())) {
        return;
    }
    clearOnlinePlaybackState(/*emitExternal=*/true);
    m_queue.clear();
    std::vector<PlaybackEngine::QueueItem> items;
    items.reserve(all.size());
    for (const LibraryModel::Entry& e : all) {
        m_queue.push_back({e.path, e.title, e.artist, LibraryModel::artworkUrl(e), e.artwork,
                           e.embeddedArtwork, e.cueStart, e.cueEnd, e.videoPath, e.videoOffsetMs,
                           e.storyboardPath, e.duration, e.previewTimeMs});
        items.push_back({e.path, e.cueStart, e.cueEnd, e.album, e.bpm, e.duration});
    }
    const int generation = ++m_generation;
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, items = std::move(items), entryIndex, generation]() mutable {
            e->playQueue(std::move(items), entryIndex, generation);
        },
        Qt::QueuedConnection);
}

void PlaybackController::playGroup(LibraryModel* library, const QString& kind, const QString& key) {
    if (library == nullptr || key.isEmpty()) {
        return;
    }
    std::vector<LibraryModel::Entry> matched;
    for (const LibraryModel::Entry& e : library->entries()) {
        if (!library->matchesFilter(e)) {
            continue;
        }
        bool hit = false;
        if (kind == QLatin1String("artist")) {
            const QStringList keys = LibraryModel::artistKeys(e);
            hit = keys.contains(key);
        } else {
            hit = LibraryModel::groupKey(e, kind) == key;
        }
        if (hit) {
            matched.push_back(e);
        }
    }
    if (matched.empty()) {
        return;
    }
    if (kind == QLatin1String("album")) {
        std::stable_sort(matched.begin(), matched.end(), [](const auto& a, const auto& b) {
            const int da = a.discNumber > 0 ? a.discNumber : 1;
            const int db = b.discNumber > 0 ? b.discNumber : 1;
            if (da != db) {
                return da < db;
            }
            const int ta = a.trackNumber > 0 ? a.trackNumber : 999999;
            const int tb = b.trackNumber > 0 ? b.trackNumber : 999999;
            return ta < tb;
        });
    }
    clearOnlinePlaybackState(/*emitExternal=*/true);
    m_queue.clear();
    std::vector<PlaybackEngine::QueueItem> items;
    items.reserve(matched.size());
    for (const LibraryModel::Entry& e : matched) {
        m_queue.push_back({e.path, e.title, e.artist, LibraryModel::artworkUrl(e), e.artwork,
                           e.embeddedArtwork, e.cueStart, e.cueEnd, e.videoPath, e.videoOffsetMs,
                           e.storyboardPath, e.duration, e.previewTimeMs});
        items.push_back({e.path, e.cueStart, e.cueEnd, e.album, e.bpm, e.duration});
    }
    const int generation = ++m_generation;
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, items = std::move(items), generation]() mutable {
            e->playQueue(std::move(items), 0, generation);
        },
        Qt::QueuedConnection);
}

void PlaybackController::enqueueFromLibrary(LibraryModel* library, int row) {
    if (library == nullptr || row < 0 || row >= library->count()) {
        return;
    }
    if (!hasTrack()) {
        playFromLibrary(library, row);
        return;
    }
    const std::vector<LibraryModel::Entry> visible = library->visibleEntries();
    if (row >= static_cast<int>(visible.size()) || visible[static_cast<std::size_t>(row)].path.startsWith(
                                                       QLatin1String("online://"), Qt::CaseInsensitive)) {
        return;
    }
    const LibraryModel::Entry& entry = visible[static_cast<std::size_t>(row)];
    m_queue.push_back({entry.path, entry.title, entry.artist, LibraryModel::artworkUrl(entry), entry.artwork,
                       entry.embeddedArtwork, entry.cueStart, entry.cueEnd, entry.videoPath,
                       entry.videoOffsetMs, entry.storyboardPath, entry.duration, entry.previewTimeMs});
    const PlaybackEngine::QueueItem item{entry.path,  entry.cueStart, entry.cueEnd,
                                         entry.album, entry.bpm,      entry.duration};
    QMetaObject::invokeMethod(m_engine, [e = m_engine, item] { e->appendTrack(item); }, Qt::QueuedConnection);
}

int PlaybackController::enqueueAllFromLibrary(LibraryModel* library) {
    if (library == nullptr || library->count() <= 0) {
        return 0;
    }
    const std::vector<LibraryModel::Entry> visible = library->visibleEntries();
    if (visible.empty()) {
        return 0;
    }
    int firstLocalRow = -1;
    for (int i = 0; i < static_cast<int>(visible.size()); ++i) {
        if (!visible[static_cast<std::size_t>(i)].path.startsWith(QLatin1String("online://"),
                                                                  Qt::CaseInsensitive)) {
            firstLocalRow = i;
            break;
        }
    }
    if (firstLocalRow < 0) {
        return 0;
    }
    if (!hasTrack()) {
        playFromLibrary(library, firstLocalRow);
        int localCount = 0;
        for (const auto& e : visible) {
            if (!e.path.startsWith(QLatin1String("online://"), Qt::CaseInsensitive)) {
                ++localCount;
            }
        }
        return localCount;
    }
    constexpr std::size_t kMaxBatchEnqueue = 500;
    std::vector<PlaybackEngine::QueueItem> items;
    items.reserve(std::min(visible.size(), kMaxBatchEnqueue));
    for (std::size_t i = 0; i < visible.size() && items.size() < kMaxBatchEnqueue; ++i) {
        const LibraryModel::Entry& entry = visible[i];
        if (entry.path.startsWith(QLatin1String("online://"), Qt::CaseInsensitive)) {
            continue;
        }
        m_queue.push_back({entry.path, entry.title, entry.artist, LibraryModel::artworkUrl(entry),
                           entry.artwork, entry.embeddedArtwork, entry.cueStart, entry.cueEnd,
                           entry.videoPath, entry.videoOffsetMs, entry.storyboardPath, entry.duration,
                           entry.previewTimeMs});
        items.push_back({entry.path, entry.cueStart, entry.cueEnd, entry.album, entry.bpm, entry.duration});
    }
    if (items.empty()) {
        return 0;
    }
    const int added = static_cast<int>(items.size());
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, items = std::move(items)]() mutable { e->appendTracks(std::move(items)); },
        Qt::QueuedConnection);
    return added;
}

void PlaybackController::playNextFromLibrary(LibraryModel* library, int row) {
    if (library == nullptr || row < 0 || row >= library->count()) {
        return;
    }
    if (!hasTrack()) {
        playFromLibrary(library, row);
        return;
    }
    const std::vector<LibraryModel::Entry> visible = library->visibleEntries();
    if (row >= static_cast<int>(visible.size()) || visible[static_cast<std::size_t>(row)].path.startsWith(
                                                       QLatin1String("online://"), Qt::CaseInsensitive)) {
        return;
    }
    const LibraryModel::Entry& entry = visible[static_cast<std::size_t>(row)];
    m_queue.push_back({entry.path, entry.title, entry.artist, LibraryModel::artworkUrl(entry), entry.artwork,
                       entry.embeddedArtwork, entry.cueStart, entry.cueEnd, entry.videoPath,
                       entry.videoOffsetMs, entry.storyboardPath, entry.duration, entry.previewTimeMs});
    const PlaybackEngine::QueueItem item{entry.path,  entry.cueStart, entry.cueEnd,
                                         entry.album, entry.bpm,      entry.duration};
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, item] { e->insertNextTrack(item); }, Qt::QueuedConnection);
}

void PlaybackController::playQueueEntry(int entry) {
    if (entry < 0 || entry >= static_cast<int>(m_queue.size())) {
        return;
    }
    QMetaObject::invokeMethod(m_engine, [e = m_engine, entry] { e->playEntry(entry); }, Qt::QueuedConnection);
}

void PlaybackController::removeQueueEntry(int entry) {
    if (entry < 0 || entry >= static_cast<int>(m_queue.size())) {
        return;
    }
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, entry] { e->removeEntry(entry); }, Qt::QueuedConnection);
}

void PlaybackController::moveQueueEntry(int entry, int delta) {
    if (entry < 0 || entry >= static_cast<int>(m_queue.size()) || delta == 0) {
        return;
    }
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, entry, delta] { e->moveEntry(entry, delta); }, Qt::QueuedConnection);
}

void PlaybackController::sortUpNextByBpm(bool descending) {
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, descending] { e->sortUpcomingByBpm(descending); }, Qt::QueuedConnection);
}

void PlaybackController::shuffleUpNext() {
    QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->shuffleUpcoming(); }, Qt::QueuedConnection);
}

void PlaybackController::reverseUpNext() {
    QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->reverseUpcoming(); }, Qt::QueuedConnection);
}

void PlaybackController::spreadUpNextArtists() {
    std::vector<std::string> artistByEntry;
    artistByEntry.reserve(m_queue.size());
    for (const Track& t : m_queue) {
        artistByEntry.push_back(t.artist.trimmed().toCaseFolded().toStdString());
    }
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, keys = std::move(artistByEntry)] { e->spreadUpcomingArtists(keys); },
        Qt::QueuedConnection);
}

void PlaybackController::clearUpNext() {
    QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->clearUpcoming(); }, Qt::QueuedConnection);
}

QVariantList PlaybackController::queueTrackMetadata() const {
    QVariantList out;
    QSet<int> seen;
    auto pushIndex = [&](int idx) {
        if (idx < 0 || idx >= static_cast<int>(m_queue.size()) || seen.contains(idx)) {
            return;
        }
        seen.insert(idx);
        const Track& item = m_queue[static_cast<std::size_t>(idx)];
        out.append(QVariantMap{{QStringLiteral("path"), item.path},
                               {QStringLiteral("title"), item.title},
                               {QStringLiteral("artist"), item.artist},
                               {QStringLiteral("duration"), item.duration}});
    };
    pushIndex(m_state.index);
    for (const int entry : m_state.upNext) {
        pushIndex(entry);
    }
    return out;
}

void PlaybackController::deduplicateUpNext() {
    QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->deduplicateUpcoming(); }, Qt::QueuedConnection);
}

QVariantMap PlaybackController::tapTempo(qint64 timestampMs) {
    const qint64 ts = timestampMs > 0 ? timestampMs : QDateTime::currentMSecsSinceEpoch();
    const library::TapTempo::Estimate est = m_tapTempo->recordTap(ts);
    return {
        {QStringLiteral("bpm"), est.bpm},
        {QStringLiteral("tapCount"), est.tapCount},
        {QStringLiteral("stability"), est.stability},
    };
}

void PlaybackController::resetTapTempo() {
    m_tapTempo->reset();
}

namespace {

QString beatOverrideKey(const QString& path) {
    const QByteArray norm = QDir::cleanPath(path).toCaseFolded().toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(norm, QCryptographicHash::Sha256).toHex().left(16));
}

} // namespace

void PlaybackController::applyManualBeatGrid(double bpm, double offsetMs) {
    const Track* cur = current();
    const QString path = cur != nullptr ? cur->path : currentPath();
    if (path.isEmpty() || !std::isfinite(bpm) || bpm < 40.0 || bpm > 300.0) {
        return;
    }
    const double beatLen = 60000.0 / bpm;
    double wrappedOffset = std::isfinite(offsetMs) ? std::fmod(offsetMs, beatLen) : 0.0;
    if (wrappedOffset < 0.0) {
        wrappedOffset += beatLen;
    }
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("beatOverrides/") + beatOverrideKey(path),
                      QStringLiteral("%1,%2").arg(bpm, 0, 'f', 3).arg(wrappedOffset, 0, 'f', 2));
    settings.sync();

    // Cancel any in-flight automatic beat-grid worker so it cannot overwrite the manual calibration.
    ++m_kiaiGeneration;
    if (m_beatTimingCancel) {
        m_beatTimingCancel->store(true, std::memory_order_relaxed);
        m_beatTimingCancel.reset();
    }
    const QVariantList pts{QVariantMap{{QStringLiteral("timeMs"), wrappedOffset},
                                       {QStringLiteral("beatLengthMs"), beatLen},
                                       {QStringLiteral("meter"), 4}}};
    const double cueStart = cur != nullptr ? cur->cueStart : 0.0;
    const QString timingCacheKey =
        path + QLatin1Char('#') + QString::number(static_cast<qint64>(std::llround(cueStart * 1000.0)));
    m_beatTimingCache.insert(timingCacheKey, pts);
    m_beatTimingPoints = pts;
    m_hasManualBeatOverride = true;
    emit beatTimingPointsChanged();
}

void PlaybackController::clearManualBeatGrid() {
    const Track* cur = current();
    const QString path = cur != nullptr ? cur->path : currentPath();
    if (path.isEmpty()) {
        return;
    }
    QSettings settings(settingsFile(), QSettings::IniFormat);
    settings.remove(QStringLiteral("beatOverrides/") + beatOverrideKey(path));
    settings.sync();

    const QString prefix = path + QLatin1Char('#');
    for (auto it = m_beatTimingCache.begin(); it != m_beatTimingCache.end();) {
        if (it.key().startsWith(prefix)) {
            it = m_beatTimingCache.erase(it);
        } else {
            ++it;
        }
    }
    m_hasManualBeatOverride = false;
    updateKiaiIntervalsAsync();
}

void PlaybackController::togglePlay() {
    if (m_deferredOnlineTrack) {
        if (m_deferredOnlineResolving) {
            return;
        }
        m_deferredOnlineResolving = true;
        emit deferredOnlinePlayRequested(m_deferredOnlinePosition);
        return;
    }
    QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->togglePlay(); }, Qt::QueuedConnection);
}

void PlaybackController::stopIfPlayingPath(const QString& path) {
    const QString target = QDir::fromNativeSeparators(path.trimmed()).toLower();
    if (target.isEmpty() || m_queue.empty()) {
        return;
    }
    bool matched = false;
    for (const Track& t : m_queue) {
        if (QDir::fromNativeSeparators(t.path.trimmed()).toLower() == target) {
            matched = true;
            break;
        }
    }
    if (!matched) {
        return;
    }
    const bool prevShuffle = m_state.shuffle;
    const int prevRepeat = m_state.repeat;
    ++m_generation;
    m_queue.clear();
    m_onlineQueueActive = false;
    clearOnlinePlaybackState(/*emitExternal=*/true);
    m_state = State{};
    m_state.shuffle = prevShuffle;
    m_state.repeat = prevRepeat;
    m_state.generation = m_generation;
    m_trackWaveform.clear();
    QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->stopAndClear(); }, Qt::BlockingQueuedConnection);
    emit trackWaveformChanged();
    emit trackChanged();
    emit stateChanged();
    emit upNextChanged();
}

void PlaybackController::next() {
    if (m_onlineQueueActive) {
        emit onlineNextRequested();
        return;
    }
    m_pendingLocalSteps.fetch_add(1, std::memory_order_acq_rel);
    QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->drainPendingSteps(); }, Qt::QueuedConnection);
}

void PlaybackController::previous() {
    if (m_onlineQueueActive) {
        if (hasTrack() && !m_state.liveStream && m_state.position > 4.0) {
            seek(0.0);
            return;
        }
        emit onlinePreviousRequested();
        return;
    }
    m_pendingLocalSteps.fetch_sub(1, std::memory_order_acq_rel);
    QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->drainPendingSteps(); }, Qt::QueuedConnection);
}

void PlaybackController::seek(double seconds) {
    if (!hasTrack() || m_state.liveStream || !std::isfinite(seconds)) {
        return;
    }
    double clamped = std::max(0.0, seconds);
    if (m_state.duration > 0.05) {
        clamped = std::min(clamped, m_state.duration);
    }
    const int gen = m_generation;
    if (m_deferredOnlineTrack) {
        m_deferredOnlinePosition = clamped;
        m_state.position = clamped;
        emit positionChanged();
        return;
    }
    if (m_pendingSeekOnStreamReady > 0.5 && m_pendingSeekGeneration == m_generation) {
        m_pendingSeekOnStreamReady = clamped;
    }
    const std::uint64_t seq = ++m_pendingSeekSeq;
    m_state.position = clamped; // the bar & lyrics follow immediately without waiting on engine round-trip
    if (m_clock) {
        audio::ClockSnapshot snap = m_clock->snapshot();
        snap.sourceSeconds = clamped;
        snap.hostTimeSeconds = audio::PlaybackClock::monotonicHostSeconds();
        // Bit 63 marks UI-initiated seek snapshots so they can never collide with engine generations.
        snap.generation = (1ULL << 63) | (++m_uiClockSeq);
        m_clock->publish(snap);
    }
    emit positionChanged();
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, clamped, gen, seq] { e->seek(clamped, gen, seq); }, Qt::QueuedConnection);
}

double PlaybackController::extrapolatedPosition() const {
    if (!m_clock || !m_clockSmoother) {
        return m_state.position;
    }
    return m_clockSmoother->sampleNow(*m_clock);
}

void PlaybackController::setCrossfeedPreset(const QString& preset) {
    const QString normalized = normalizeCrossfeedName(preset);
    if (normalized == m_crossfeedPreset) {
        return;
    }
    m_crossfeedPreset = normalized;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setBalance(double balance) {
    balance = std::round(std::clamp(balance, -1.0, 1.0) * 100.0) / 100.0;
    if (std::abs(balance) < 0.02) {
        balance = 0.0; // center snap detent
    }
    if (balance == m_balance) {
        return;
    }
    m_balance = balance;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setMonoDownmix(bool mono) {
    if (mono == m_monoDownmix) {
        return;
    }
    m_monoDownmix = mono;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setSwapChannels(bool swap) {
    if (swap == m_swapChannels) {
        return;
    }
    m_swapChannels = swap;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setStereoWidth(double width) {
    width = std::round(std::clamp(width, 0.0, 2.0) * 100.0) / 100.0;
    if (std::abs(width - 1.0) < 0.02) {
        width = 1.0; // natural 100% bypass snap detent
    }
    if (width == m_stereoWidth) {
        return;
    }
    m_stereoWidth = width;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setVocalRemover(bool enabled) {
    setVocalReduction(enabled ? 1.0 : 0.0);
}

void PlaybackController::setVocalReduction(double amount) {
    amount = std::round(std::clamp(amount, 0.0, 1.0) * 100.0) / 100.0;
    if (amount < 0.02) {
        amount = 0.0; // clean zero bypass detent
    }
    const bool enabled = amount > 0.0;
    if (amount == m_vocalReduction && enabled == m_vocalRemover) {
        return;
    }
    m_vocalReduction = amount;
    m_vocalRemover = enabled;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setNightDynamics(const QString& mode) {
    const QString normalized = normalizeNightDynamicsName(mode);
    if (normalized == m_nightDynamics) {
        return;
    }
    m_nightDynamics = normalized;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setTubeWarmth(double warmth) {
    warmth = std::round(std::clamp(warmth, 0.0, 1.0) * 100.0) / 100.0;
    if (warmth < 0.02) {
        warmth = 0.0; // clean zero bypass detent
    }
    if (warmth == m_tubeWarmth) {
        return;
    }
    m_tubeWarmth = warmth;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setMonitorMode(const QString& mode) {
    const QString normalized = normalizeMonitorModeName(mode);
    if (normalized == m_monitorMode) {
        return;
    }
    m_monitorMode = normalized;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setMonoBassHz(int hz) {
    const int normalized = (hz == 80 || hz == 120 || hz == 160) ? hz : 0;
    if (normalized == m_monoBassHz) {
        return;
    }
    m_monoBassHz = normalized;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setChannelDelayMs(double ms) {
    ms = std::round(std::clamp(ms, -2.0, 2.0) * 100.0) / 100.0;
    if (std::abs(ms) < 0.025) {
        ms = 0.0; // center snap detent for bit-perfect bypass
    }
    if (ms == m_channelDelayMs) {
        return;
    }
    m_channelDelayMs = ms;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setLoudnessCompensation(bool enabled) {
    if (enabled == m_loudnessCompensation) {
        return;
    }
    m_loudnessCompensation = enabled;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setSilenceSkipMode(const QString& mode) {
    const QString norm = normalizeSilenceSkipName(mode);
    if (norm == m_silenceSkipMode) {
        return;
    }
    m_silenceSkipMode = norm;
    const audio::SilenceSkipMode engMode = toSilenceSkipMode(norm);
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, engMode] { e->setSilenceSkipMode(engMode); }, Qt::QueuedConnection);
    emit spatialChanged();
}

void PlaybackController::setSubsonicFilter(bool enabled) {
    if (enabled == m_subsonicFilter) {
        return;
    }
    m_subsonicFilter = enabled;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setTiltDb(double db) {
    double clamped = std::round(std::clamp(db, -6.0, 6.0) * 10.0) / 10.0;
    if (std::abs(clamped) < 0.05) {
        clamped = 0.0;
    }
    if (std::abs(clamped - m_tiltDb) < 0.01) {
        return;
    }
    m_tiltDb = clamped;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setChannelTrimDb(double db) {
    double clamped = std::round(std::clamp(db, -3.0, 3.0) * 10.0) / 10.0;
    if (std::abs(clamped) < 0.05) {
        clamped = 0.0;
    }
    if (std::abs(clamped - m_channelTrimDb) < 0.01) {
        return;
    }
    m_channelTrimDb = clamped;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::setCdDeEmphasis(bool enabled) {
    if (enabled == m_cdDeEmphasis) {
        return;
    }
    m_cdDeEmphasis = enabled;
    pushSpatialToEngine();
    emit spatialChanged();
}

void PlaybackController::resetAllDsp() {
    setEqEnabled(false);
    setConvolverEnabled(false);
    setCrossfeedPreset(QStringLiteral("off"));
    setBalance(0.0);
    setMonoDownmix(false);
    setSwapChannels(false);
    setStereoWidth(1.0);
    setVocalRemover(false);
    setNightDynamics(QStringLiteral("off"));
    setTubeWarmth(0.0);
    setMonitorMode(QStringLiteral("stereo"));
    setMonoBassHz(0);
    setChannelDelayMs(0.0);
    setLoudnessCompensation(false);
    setSilenceSkipMode(QStringLiteral("off"));
    setSubsonicFilter(false);
    setTiltDb(0.0);
    setChannelTrimDb(0.0);
    setCdDeEmphasis(false);
    setSpeed(1.0);
    setPitchSemitones(0.0);
    setReplayGainMode(QStringLiteral("off"));
    setSmartCrossfade(false);
    setCrossfadeSeconds(0.0);
    setHitsoundEnabled(false);
}

void PlaybackController::applyListeningScene(const QString& sceneId) {
    if (sceneId == QStringLiteral("bitperfect")) {
        resetAllDsp();
        setVolume(1.0);
    } else if (sceneId == QStringLiteral("latenight")) {
        setCrossfeedPreset(QStringLiteral("default"));
        setReplayGainMode(QStringLiteral("track"));
        setSmartCrossfade(true);
        setVocalRemover(false);
        setNightDynamics(QStringLiteral("night"));
        setTubeWarmth(0.25);
        setLoudnessCompensation(true);
        setMonitorMode(QStringLiteral("stereo"));
        setMonoDownmix(false);
        setSwapChannels(false);
        setStereoWidth(1.0);
        setSpeed(1.0);
        setPitchSemitones(0.0);
    } else if (sceneId == QStringLiteral("practice")) {
        setPreservePitch(true);
        setStretchAlgorithm(QStringLiteral("rubberband"));
        setLoopAutoStep(true);
        setLoopStepIncrement(0.05);
        setLoopStepTargetSpeed(1.0);
        setSmartCrossfade(false);
        setCrossfadeSeconds(0.0);
        setVocalRemover(false);
        setNightDynamics(QStringLiteral("off"));
        setTubeWarmth(0.0);
        setMonitorMode(QStringLiteral("stereo"));
    } else if (sceneId == QStringLiteral("karaoke")) {
        setVocalRemover(true);
        setNightDynamics(QStringLiteral("off"));
        setTubeWarmth(0.0);
        setMonitorMode(QStringLiteral("stereo"));
        setStereoWidth(1.15);
        setMonoDownmix(false);
        setReplayGainMode(QStringLiteral("track"));
        setPreservePitch(true);
        setSpeed(1.0);
        setPitchSemitones(0.0);
    }
}

void PlaybackController::pushSpatialToEngine() {
    const double volumeAttenDb = std::clamp((1.0 - m_volume) * kVolumeRangeDb, 0.0, 50.0);
    const audio::SpatialSettings settings{toCrossfeedPreset(m_crossfeedPreset),
                                          m_balance,
                                          m_monoDownmix,
                                          m_swapChannels,
                                          m_stereoWidth,
                                          m_vocalRemover,
                                          toNightDynamicsMode(m_nightDynamics),
                                          m_tubeWarmth,
                                          toMonitorMode(m_monitorMode),
                                          m_monoBassHz,
                                          m_channelDelayMs,
                                          m_loudnessCompensation,
                                          volumeAttenDb,
                                          m_subsonicFilter,
                                          m_tiltDb,
                                          m_channelTrimDb,
                                          m_cdDeEmphasis,
                                          m_vocalReduction};
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, settings] { e->setSpatial(settings); }, Qt::QueuedConnection);
}

void PlaybackController::setSpectrumEnabled(bool enabled) {
    if (enabled == m_spectrumEnabled) {
        return;
    }
    m_spectrumEnabled = enabled;
    if (!enabled) {
        for (QVariant& v : m_spectrum) {
            v = 0.0;
        }
        emit spectrumChanged();
    }
    QMetaObject::invokeMethod(
        m_engine, [e = m_engine, enabled] { e->setSpectrumEnabled(enabled); }, Qt::QueuedConnection);
    emit spectrumEnabledChanged();
}

void PlaybackController::setSleepTimer(int minutes) {
    m_sleepTimer.stop();
    if (minutes < 0) {
        m_sleepTimerRemaining = 0;
        m_sleepAfterTrack = true;
    } else if (minutes == 0) {
        m_sleepTimerRemaining = 0;
        m_sleepAfterTrack = false;
    } else {
        m_sleepAfterTrack = false;
        m_sleepTimerRemaining = minutes * 60;
        m_sleepTimer.start();
    }
    emit sleepTimerChanged();
}

void PlaybackController::toggleLoopAB() {
    if (!hasTrack() || m_state.duration <= 0.5) {
        clearLoop();
        return;
    }
    if (m_loopA < 0.0) {
        m_loopA = std::clamp(m_state.position, 0.0, m_state.duration);
        m_loopB = -1.0;
        m_loopPassCount = 0;
        m_loopWrapping = false;
    } else if (m_loopB < 0.0) {
        const double pos = std::clamp(m_state.position, 0.0, m_state.duration);
        if (pos <= m_loopA + 0.25) {
            // Clicked B before advancing past A: clear instead of locking an invalid zero loop.
            m_loopA = -1.0;
            m_loopB = -1.0;
            m_loopPassCount = 0;
            m_loopWrapping = false;
        } else {
            m_loopB = pos;
            m_loopPassCount = 1;
            m_loopWrapping = false;
            seek(m_loopA);
        }
    } else {
        m_loopA = -1.0;
        m_loopB = -1.0;
        m_loopPassCount = 0;
        m_loopWrapping = false;
    }
    emit loopChanged();
}

void PlaybackController::clearLoop() {
    if (m_loopA < 0.0 && m_loopB < 0.0 && m_loopPassCount == 0) {
        return;
    }
    m_loopA = -1.0;
    m_loopB = -1.0;
    m_loopPassCount = 0;
    m_loopWrapping = false;
    emit loopChanged();
}

QVariantList PlaybackController::kiaiIntervals() const {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_kiaiIntervals.size()));
    for (const auto& iv : m_kiaiIntervals) {
        out.append(QVariantMap{{QStringLiteral("start"), iv.first}, {QStringLiteral("end"), iv.second}});
    }
    return out;
}

void PlaybackController::setCanonicalOnlineTrackKey(const QString& key) {
    m_canonicalOnlineTrackKey = key.trimmed();
}

QString PlaybackController::kiaiStorageKey() const {
    const Track* cur = current();
    const QString path = cur != nullptr ? cur->path : currentPath();
    if (!m_canonicalOnlineTrackKey.isEmpty() &&
        (audio::Decoder::isStreamUrl(path.toStdString()) || m_isOnlineStreamCached ||
         path.startsWith(QLatin1String("online://"), Qt::CaseInsensitive))) {
        return m_canonicalOnlineTrackKey;
    }
    return path;
}

std::vector<std::pair<double, double>>
PlaybackController::detectAutoKiaiIntervals(double duration, const std::vector<double>& waveform) {
    std::vector<std::pair<double, double>> out;
    if (!(duration >= 35.0) || waveform.size() < 24) {
        return out;
    }
    const std::size_t n = waveform.size();
    const double secPerBar = duration / static_cast<double>(n);

    // 1. 5-tap smooth Gaussian filter to suppress single-bar transients & isolate sustained sections.
    std::vector<double> smooth(n, 0.0);
    constexpr double kW[5] = {0.10, 0.20, 0.40, 0.20, 0.10};
    for (std::size_t i = 0; i < n; ++i) {
        double acc = 0.0;
        double wSum = 0.0;
        for (int k = -2; k <= 2; ++k) {
            const int idx = static_cast<int>(i) + k;
            if (idx >= 0 && idx < static_cast<int>(n)) {
                const double v = std::clamp(waveform[static_cast<std::size_t>(idx)], 0.0, 1.0);
                acc += v * kW[k + 2];
                wSum += kW[k + 2];
            }
        }
        smooth[i] = wSum > 0.0 ? (acc / wSum) : 0.0;
    }

    // 2. Collect audible bars to measure true dynamic contrast (reject flat ambient / silent tracks).
    std::vector<double> audible;
    audible.reserve(n);
    for (double v : smooth) {
        if (v >= 0.05) {
            audible.push_back(v);
        }
    }
    if (audible.size() < n / 3) {
        return out;
    }
    std::sort(audible.begin(), audible.end());
    auto pct = [&audible](double p) -> double {
        const std::size_t idx =
            std::min(audible.size() - 1,
                     static_cast<std::size_t>(std::floor(p * static_cast<double>(audible.size() - 1))));
        return audible[idx];
    };
    const double p25 = pct(0.25);
    const double p50 = pct(0.50);
    const double p95 = pct(0.95);
    const double contrast = p95 - p25;
    if (p95 < 0.45 || contrast < 0.07) {
        return out;
    }

    // 3. Extract sustained climax intervals using hysteresis, skipping intro (<10%) and outro (>95%).
    const std::size_t scanStart = std::max<std::size_t>(1, n / 10);
    const std::size_t scanEnd = std::min<std::size_t>(n, (n * 95) / 100);
    auto extractAt = [&](double enterThresh) {
        const double exitThresh = std::max(0.25, enterThresh - std::max(0.04, contrast * 0.24));
        std::vector<std::pair<double, double>> segs;
        bool inside = false;
        std::size_t segStart = 0;
        for (std::size_t i = scanStart; i < scanEnd; ++i) {
            if (!inside && smooth[i] >= enterThresh) {
                inside = true;
                segStart = i;
            } else if (inside && smooth[i] < exitThresh) {
                segs.emplace_back(static_cast<double>(segStart) * secPerBar,
                                  static_cast<double>(i) * secPerBar);
                inside = false;
            }
        }
        if (inside) {
            segs.emplace_back(static_cast<double>(segStart) * secPerBar,
                              static_cast<double>(scanEnd) * secPerBar);
        }
        // Bridge brief dips (< 4.0 s) inside the same chorus
        std::vector<std::pair<double, double>> merged;
        for (const auto& iv : segs) {
            if (!merged.empty() && iv.first - merged.back().second < 4.0) {
                merged.back().second = iv.second;
            } else {
                merged.push_back(iv);
            }
        }
        // Keep genuine chorus-length climaxes (>= 7.0 s)
        std::erase_if(merged, [](const auto& iv) { return (iv.second - iv.first) < 7.0; });
        return merged;
    };

    double enterThresh = std::clamp(p50 + 0.42 * (p95 - p50), 0.54, 0.90);
    auto candidates = extractAt(enterThresh);
    // If heavily brickwalled pop causes >44% of the song to light up, tighten threshold until true drops
    // emerge
    for (int iter = 0; iter < 5 && !candidates.empty(); ++iter) {
        double totalDur = 0.0;
        for (const auto& iv : candidates) {
            totalDur += (iv.second - iv.first);
        }
        if (totalDur <= duration * 0.44) {
            break;
        }
        enterThresh = std::min(0.95, enterThresh + 0.045);
        auto tighter = extractAt(enterThresh);
        if (tighter.empty()) {
            break;
        }
        candidates = std::move(tighter);
    }

    // Score and cap to the top 3 highest-energy choruses (in chronological order)
    if (candidates.size() > 3) {
        struct Scored {
            std::pair<double, double> iv;
            double score = 0.0;
        };
        std::vector<Scored> scored;
        scored.reserve(candidates.size());
        for (const auto& iv : candidates) {
            const std::size_t b0 = std::min(n - 1, static_cast<std::size_t>(iv.first / secPerBar));
            const std::size_t b1 =
                std::min(n, std::max(b0 + 1, static_cast<std::size_t>(iv.second / secPerBar)));
            double sum = 0.0;
            for (std::size_t i = b0; i < b1; ++i) {
                sum += smooth[i];
            }
            const double avg = sum / static_cast<double>(b1 - b0);
            scored.push_back({iv, avg * std::sqrt(iv.second - iv.first)});
        }
        std::sort(scored.begin(), scored.end(),
                  [](const Scored& a, const Scored& b) { return a.score > b.score; });
        scored.resize(3);
        candidates.clear();
        for (const auto& s : scored) {
            candidates.push_back(s.iv);
        }
        std::sort(candidates.begin(), candidates.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
    }

    // Round cleanly to 0.1 s for crisp UI display
    for (auto& iv : candidates) {
        iv.first = std::round(std::clamp(iv.first, 0.0, duration) * 10.0) / 10.0;
        iv.second = std::round(std::clamp(iv.second, iv.first, duration) * 10.0) / 10.0;
        if (iv.second - iv.first >= 5.0) {
            out.push_back(iv);
        }
    }
    return out;
}

void PlaybackController::rebuildEffectiveKiaiIntervals() {
    std::vector<std::pair<double, double>> nextIntervals;
    QString nextSource;

    const QString storageKey = kiaiStorageKey();
    if (!storageKey.isEmpty()) {
        auto custom = UserLibrary::trackKiaiIntervals(storageKey);
        if (!custom.empty()) {
            nextIntervals = std::move(custom);
            nextSource = QStringLiteral("custom");
        }
    }
    if (nextIntervals.empty() && !m_chartKiaiIntervals.empty()) {
        nextIntervals = m_chartKiaiIntervals;
        nextSource = QStringLiteral("beatmap");
    }
    if (nextIntervals.empty() && !m_trackWaveform.isEmpty() && duration() >= 35.0) {
        std::vector<double> wf;
        wf.reserve(static_cast<std::size_t>(m_trackWaveform.size()));
        for (const QVariant& v : m_trackWaveform) {
            wf.push_back(v.toDouble());
        }
        auto autoIvs = detectAutoKiaiIntervals(duration(), wf);
        if (!autoIvs.empty()) {
            nextIntervals = std::move(autoIvs);
            nextSource = QStringLiteral("auto");
        }
    }

    const double pos = position();
    bool nextActive = false;
    if (m_state.playing && !nextIntervals.empty()) {
        auto it =
            std::upper_bound(nextIntervals.begin(), nextIntervals.end(), pos,
                             [](double p, const std::pair<double, double>& iv) { return p < iv.first; });
        if (it != nextIntervals.begin()) {
            --it;
            nextActive = (pos >= it->first && pos < it->second);
        }
    }

    const bool changed =
        (nextIntervals != m_kiaiIntervals) || (nextSource != m_kiaiSource) || (nextActive != m_kiaiActive);
    m_kiaiIntervals = std::move(nextIntervals);
    m_kiaiSource = std::move(nextSource);
    m_kiaiActive = nextActive;
    if (changed) {
        emit kiaiChanged();
    }
}

void PlaybackController::toggleMarkKiai() {
    if (!hasTrack() || !(duration() > 0.0)) {
        return;
    }
    const double pos = std::round(std::clamp(extrapolatedPosition(), 0.0, duration()) * 10.0) / 10.0;
    if (m_kiaiMarkStart < 0.0) {
        m_kiaiMarkStart = pos;
        emit kiaiChanged();
        return;
    }
    const double startSec = std::min(m_kiaiMarkStart, pos);
    const double endSec = std::max(m_kiaiMarkStart, pos);
    m_kiaiMarkStart = -1.0;
    if (endSec - startSec >= 1.5) {
        const QString key = kiaiStorageKey();
        if (!key.isEmpty()) {
            UserLibrary::addTrackKiaiInterval(key, startSec, endSec);
        }
        rebuildEffectiveKiaiIntervals();
    }
    emit kiaiChanged();
}

void PlaybackController::cancelMarkKiai() {
    if (m_kiaiMarkStart < 0.0) {
        return;
    }
    m_kiaiMarkStart = -1.0;
    emit kiaiChanged();
}

void PlaybackController::addCustomKiaiInterval(double startSec, double endSec) {
    if (!hasTrack()) {
        return;
    }
    const QString key = kiaiStorageKey();
    if (key.isEmpty()) {
        return;
    }
    UserLibrary::addTrackKiaiInterval(key, startSec, endSec);
    m_kiaiMarkStart = -1.0;
    rebuildEffectiveKiaiIntervals();
}

void PlaybackController::removeCustomKiaiInterval(double startSec) {
    const QString key = kiaiStorageKey();
    if (key.isEmpty()) {
        return;
    }
    UserLibrary::removeTrackKiaiInterval(key, startSec);
    rebuildEffectiveKiaiIntervals();
}

void PlaybackController::clearCustomKiaiIntervals() {
    const QString key = kiaiStorageKey();
    if (key.isEmpty()) {
        return;
    }
    UserLibrary::clearTrackKiaiIntervals(key);
    m_kiaiMarkStart = -1.0;
    rebuildEffectiveKiaiIntervals();
}

void PlaybackController::addLoopAsKiai() {
    if (!hasTrack() || m_loopA < 0.0 || m_loopB <= m_loopA + 1.0) {
        return;
    }
    addCustomKiaiInterval(m_loopA, m_loopB);
}

double
PlaybackController::pickChorusPreviewSeconds(double duration, double currentPos,
                                             const std::vector<std::pair<double, double>>& kiaiIntervals,
                                             const std::vector<double>& waveform) {
    if (!(duration > 0.0)) {
        return 0.0;
    }
    if (!kiaiIntervals.empty()) {
        for (const auto& iv : kiaiIntervals) {
            if (iv.first > currentPos + 1.5 && iv.first < duration) {
                return std::clamp(iv.first, 0.0, duration);
            }
        }
        return std::clamp(kiaiIntervals.front().first, 0.0, duration);
    }
    if (waveform.size() >= 16) {
        const std::size_t n = waveform.size();
        const std::size_t startBar = n / 5;
        const std::size_t endBar = (n * 3) / 4;
        const std::size_t win = 5;
        std::size_t bestBar = startBar;
        double bestEnergy = -1.0;
        for (std::size_t i = startBar; i + win <= endBar && i + win <= n; ++i) {
            double sum = 0.0;
            for (std::size_t k = 0; k < win; ++k) {
                sum += waveform[i + k];
            }
            if (sum > bestEnergy) {
                bestEnergy = sum;
                bestBar = i;
            }
        }
        if (bestEnergy > 0.05) {
            const double frac = static_cast<double>(bestBar) / static_cast<double>(n);
            return std::clamp(frac * duration, 0.0, duration);
        }
    }
    return duration * 0.40;
}

double PlaybackController::jumpToChorusPreview() {
    const double dur = duration();
    if (!hasTrack() || !(dur > 0.0)) {
        return -1.0;
    }
    // Prefer the beatmap mapper's explicit PreviewTime (.osu [General]) on first jump.
    if (const Track* cur = current(); cur != nullptr && cur->previewTimeMs > 0) {
        const double previewSec = static_cast<double>(cur->previewTimeMs) / 1000.0;
        if (previewSec >= 1.0 && previewSec <= dur - 2.0 && std::abs(position() - previewSec) > 2.0) {
            seek(previewSec);
            return previewSec;
        }
    }
    std::vector<double> wf;
    wf.reserve(static_cast<std::size_t>(m_trackWaveform.size()));
    for (const QVariant& v : m_trackWaveform) {
        wf.push_back(v.toDouble());
    }
    const double target = pickChorusPreviewSeconds(dur, position(), m_kiaiIntervals, wf);
    seek(target);
    return target;
}

void PlaybackController::setLoopAutoStep(bool enabled) {
    if (enabled == m_loopAutoStep) {
        return;
    }
    m_loopAutoStep = enabled;
    emit loopChanged();
}

void PlaybackController::setLoopStepIncrement(double increment) {
    const double norm = std::round(std::clamp(increment, 0.01, 0.25) * 100.0) / 100.0;
    if (std::abs(norm - m_loopStepIncrement) < 0.001) {
        return;
    }
    m_loopStepIncrement = norm;
    emit loopChanged();
}

void PlaybackController::setLoopStepTargetSpeed(double target) {
    const double norm = normalizeSpeed(std::clamp(target, 0.50, 2.00));
    if (std::abs(norm - m_loopStepTargetSpeed) < 0.001) {
        return;
    }
    m_loopStepTargetSpeed = norm;
    emit loopChanged();
}

void PlaybackController::exportCurrentClipToWav(const QUrl& outputUrl) {
    if (m_exportingClip) {
        return;
    }
    const Track* cur = current();
    const QString outPath = outputUrl.isLocalFile() ? outputUrl.toLocalFile() : outputUrl.toString();
    if (!cur || cur->path.isEmpty() || outPath.isEmpty()) {
        return;
    }
    if (cur->path.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
        cur->path.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        m_clipExportStatus = tr("Offline WAV export is available for local files only.");
        emit clipExportChanged();
        return;
    }

    audio::ClipExportOptions opts{};
    opts.sourcePath = std::filesystem::path(cur->path.toStdWString());
    opts.outputPath = std::filesystem::path(outPath.toStdWString());
    if (m_loopA >= 0.0 && m_loopB > m_loopA + 0.1) {
        opts.startSeconds = cur->cueStart + m_loopA;
        opts.endSeconds = cur->cueStart + m_loopB;
    } else if (cur->cueStart > 0.0 || cur->cueEnd >= 0.0) {
        opts.startSeconds = cur->cueStart;
        opts.endSeconds = cur->cueEnd;
    }
    opts.speed = m_speed;
    opts.pitchSemitones = m_pitchSemitones;
    opts.preservePitch = m_preservePitch;
    opts.stretchAlgorithm = m_stretchAlgorithm == QStringLiteral("signalsmith")
                                ? audio::StretchAlgorithm::Signalsmith
                                : audio::StretchAlgorithm::RubberBandR3;
    opts.eq = *m_eqSettings;
    opts.spatial = audio::SpatialSettings{toCrossfeedPreset(m_crossfeedPreset),
                                          m_balance,
                                          m_monoDownmix,
                                          m_swapChannels,
                                          m_stereoWidth,
                                          m_vocalRemover,
                                          toNightDynamicsMode(m_nightDynamics),
                                          m_tubeWarmth,
                                          audio::MonitorMode::Stereo,
                                          m_monoBassHz,
                                          m_channelDelayMs,
                                          false,
                                          0.0,
                                          m_subsonicFilter,
                                          m_tiltDb,
                                          m_channelTrimDb,
                                          m_cdDeEmphasis,
                                          m_vocalReduction};

    m_exportingClip = true;
    m_clipExportStatus = tr("Rendering 24-bit WAV…");
    emit clipExportChanged();

    const QPointer<PlaybackController> self(this);
    QThreadPool::globalInstance()->start([self, opts = std::move(opts)] {
        const auto res = audio::exportProcessedWav(opts);
        if (!self) {
            return;
        }
        const QString msg =
            res ? tr("Exported %1 s · %2 kHz 24-bit WAV")
                      .arg(res->durationSeconds, 0, 'f', 1)
                      .arg(static_cast<double>(res->sampleRate) / 1000.0, 0, 'f', 1)
                : tr("Export failed: %1")
                      .arg(QString::fromUtf8(res.error().message.data(),
                                             static_cast<qsizetype>(res.error().message.size())));
        QMetaObject::invokeMethod(
            self,
            [self, msg] {
                if (!self) {
                    return;
                }
                self->m_exportingClip = false;
                self->m_clipExportStatus = msg;
                emit self->clipExportChanged();
            },
            Qt::QueuedConnection);
    });
}

double PlaybackController::nextPracticeSpeed(double currentSpeed, double stepIncrement,
                                             double targetSpeed) noexcept {
    const double cur = normalizeSpeed(currentSpeed);
    const double tgt = normalizeSpeed(std::clamp(targetSpeed, 0.50, 2.00));
    const double step = std::round(std::clamp(stepIncrement, 0.01, 0.25) * 100.0) / 100.0;
    if (cur >= tgt - 0.005) {
        return cur;
    }
    return normalizeSpeed(std::min(tgt, cur + step));
}

void PlaybackController::updateCoverAccentAsync() {
    const std::uint64_t gen = ++m_accentGeneration;
    if (m_accentReply) {
        m_accentReply->abort();
        m_accentReply->deleteLater();
        m_accentReply = nullptr;
    }
    const Track* track = current();
    if (track == nullptr) {
        if (m_coverAccent.isValid()) {
            m_coverAccent = QColor();
            emit coverAccentChanged();
        }
        return;
    }

    // Online tracks (NetEase/Deezer/etc.) store their cover in `track->artwork` (HTTP/HTTPS URL)
    // with an empty local `artworkFile`: fetch & extract Oklab accent asynchronously with caching.
    if (track->artworkFile.isEmpty()) {
        const QUrl remoteUrl = track->artwork;
        const bool isRemote = remoteUrl.isValid() &&
                              (remoteUrl.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) == 0 ||
                               remoteUrl.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) == 0);
        if (!isRemote) {
            if (m_coverAccent.isValid()) {
                m_coverAccent = QColor();
                emit coverAccentChanged();
            }
            return;
        }
        const QString urlKey = remoteUrl.toString();
        if (auto it = m_remoteAccentCache.constFind(urlKey); it != m_remoteAccentCache.constEnd()) {
            if (*it != m_coverAccent) {
                m_coverAccent = *it;
                emit coverAccentChanged();
            }
            return;
        }
        // Check CoverImageProvider's persistent remote_covers disk cache first (zero extra network traffic).
        const QString remoteCacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
                                       QStringLiteral("/remote_covers");
        const QByteArray coverHash =
            QCryptographicHash::hash(urlKey.toUtf8(), QCryptographicHash::Sha256).toHex().left(24);
        const QString cachedCoverFile =
            QDir(remoteCacheDir).filePath(QString::fromLatin1(coverHash) + QStringLiteral(".img"));
        if (QFileInfo::exists(cachedCoverFile)) {
            const QPointer<PlaybackController> self(this);
            QThreadPool::globalInstance()->start([self, gen, urlKey, cachedCoverFile] {
                QImageReader reader(cachedCoverFile);
                reader.setDecideFormatFromContent(true);
                reader.setAutoTransform(true);
                reader.setScaledSize(QSize(64, 64));
                const QColor accent = extractOklabAccent(reader.read());
                if (!self) {
                    return;
                }
                QMetaObject::invokeMethod(
                    self.data(),
                    [self, gen, urlKey, accent] {
                        if (!self) {
                            return;
                        }
                        if (self->m_remoteAccentCache.size() >= 128) {
                            self->m_remoteAccentCache.clear();
                        }
                        self->m_remoteAccentCache.insert(urlKey, accent);
                        if (gen != self->m_accentGeneration) {
                            return;
                        }
                        if (accent != self->m_coverAccent) {
                            self->m_coverAccent = accent;
                            emit self->coverAccentChanged();
                        }
                    },
                    Qt::QueuedConnection);
            });
            return;
        }
        if (!m_accentNam) {
            m_accentNam = new QNetworkAccessManager(this);
        }
        m_accentNam->setProxy(AppSettings::parseNetworkProxy(m_streamHttpProxyUrl));
        QNetworkRequest req(remoteUrl);
        req.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                                     "(KHTML, like Gecko) Chrome/126.0.0.0 Safari/537.36"));
        const QString host = remoteUrl.host().toLower();
        if (host.endsWith(QLatin1String("126.net")) || host.endsWith(QLatin1String("163.com"))) {
            req.setRawHeader("Referer", "https://music.163.com/");
        } else if (host.endsWith(QLatin1String("gtimg.cn")) || host.endsWith(QLatin1String("qq.com"))) {
            req.setRawHeader("Referer", "https://y.qq.com/");
        } else if (host.endsWith(QLatin1String("kugou.com"))) {
            req.setRawHeader("Referer", "https://www.kugou.com/");
        } else if (host.endsWith(QLatin1String("hdslb.com")) ||
                   host.endsWith(QLatin1String("bilibili.com"))) {
            req.setRawHeader("Referer", "https://www.bilibili.com/");
        }
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        req.setTransferTimeout(6000);
        QNetworkReply* reply = m_accentNam->get(req);
        m_accentReply = reply;
        const QPointer<PlaybackController> self(this);
        connect(reply, &QNetworkReply::finished, this, [self, reply, gen, urlKey] {
            const auto err = reply->error();
            static constexpr qint64 kMaxAccentBytes = 8 * 1024 * 1024;
            const QByteArray payload =
                (err == QNetworkReply::NoError) ? reply->read(kMaxAccentBytes) : QByteArray{};
            reply->deleteLater();
            if (!self || gen != self->m_accentGeneration) {
                return;
            }
            if (self->m_accentReply == reply) {
                self->m_accentReply = nullptr;
            }
            if (payload.isEmpty()) {
                if (self->m_coverAccent.isValid()) {
                    self->m_coverAccent = QColor();
                    emit self->coverAccentChanged();
                }
                return;
            }
            QThreadPool::globalInstance()->start([self, gen, urlKey, payload] {
                QImage img;
                img.loadFromData(payload);
                const QColor accent = extractOklabAccent(img);
                if (!self) {
                    return;
                }
                QMetaObject::invokeMethod(
                    self.data(),
                    [self, gen, urlKey, accent] {
                        if (!self) {
                            return;
                        }
                        if (self->m_remoteAccentCache.size() >= 128) {
                            self->m_remoteAccentCache.clear();
                        }
                        self->m_remoteAccentCache.insert(urlKey, accent);
                        if (gen != self->m_accentGeneration) {
                            return;
                        }
                        if (accent != self->m_coverAccent) {
                            self->m_coverAccent = accent;
                            emit self->coverAccentChanged();
                        }
                    },
                    Qt::QueuedConnection);
            });
        });
        return;
    }

    const QString artPath = track->artworkFile;
    const bool embedded = track->artworkEmbedded;
    const QPointer<PlaybackController> self(this);
    QThreadPool::globalInstance()->start([self, gen, artPath, embedded] {
        QImage img;
        if (embedded) {
            if (auto bytes = audio::readEmbeddedPicture(std::filesystem::path(artPath.toStdWString()))) {
                img.loadFromData(bytes->data(), static_cast<int>(bytes->size()));
            }
        } else {
            QImageReader reader(artPath);
            reader.setDecideFormatFromContent(true);
            reader.setAutoTransform(true);
            reader.setScaledSize(QSize(64, 64));
            img = reader.read();
        }
        const QColor accent = extractOklabAccent(img);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, gen, accent] {
                if (!self || gen != self->m_accentGeneration) {
                    return;
                }
                if (accent != self->m_coverAccent) {
                    self->m_coverAccent = accent;
                    emit self->coverAccentChanged();
                }
            },
            Qt::QueuedConnection);
    });
}

void PlaybackController::updateKiaiIntervalsAsync(bool emitCompanionTrackChanged) {
    const std::uint64_t gen = ++m_kiaiGeneration;
    if (m_beatTimingCancel) {
        m_beatTimingCancel->store(true, std::memory_order_relaxed);
    }
    const bool hadKiai =
        !m_kiaiIntervals.empty() || m_kiaiActive || !m_kiaiSource.isEmpty() || m_kiaiMarkStart >= 0.0;
    m_chartKiaiIntervals.clear();
    m_kiaiIntervals.clear();
    m_kiaiSource.clear();
    m_kiaiMarkStart = -1.0;
    m_kiaiActive = false;
    // Immediately apply any user-marked custom Kiai intervals for the new track before async work finishes
    rebuildEffectiveKiaiIntervals();
    if (hadKiai && m_kiaiIntervals.empty()) {
        emit kiaiChanged();
    }
    if (m_hasHitsounds || m_hasBeatmapHitsoundSamples) {
        m_hasHitsounds = false;
        m_hasBeatmapHitsoundSamples = false;
        emit hitsoundChanged();
    }
    QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->setHitsoundBank({}, {}); }, Qt::QueuedConnection);

    const Track* cur = current();
    const QString path = cur != nullptr ? cur->path : currentPath();
    const QString prevCompanionSource = m_companionSource;
    const QString prevCompanionVideo = m_companionVideoPath;
    const int prevCompanionVideoOffset = m_companionVideoOffsetMs;
    const QString prevCompanionSb = m_companionStoryboardPath;
    const int prevCompanionSbOffset = m_companionStoryboardOffsetMs;
    m_companionSource.clear();
    m_companionAudioPath.clear();
    m_companionVideoPath.clear();
    m_companionVideoOffsetMs = 0;
    m_companionStoryboardPath.clear();
    m_companionStoryboardOffsetMs = 0;

    const bool isHttpStream = audio::Decoder::isStreamUrl(path.toStdString());
    if (path.isEmpty() || (isHttpStream && m_state.liveStream)) {
        m_hasManualBeatOverride = false;
        if (!m_beatTimingPoints.isEmpty()) {
            m_beatTimingPoints.clear();
            emit beatTimingPointsChanged();
        }
        if (emitCompanionTrackChanged &&
            (!prevCompanionSource.isEmpty() || !prevCompanionVideo.isEmpty() || !prevCompanionSb.isEmpty() ||
             prevCompanionVideoOffset != 0 || prevCompanionSbOffset != 0)) {
            emit trackChanged();
        }
        return;
    }

    const double cueStart = cur != nullptr ? cur->cueStart : 0.0;
    const double cueEnd = cur != nullptr ? cur->cueEnd : -1.0;

    // Single INI read covers both crossSourceCompanion and any manual beat override.
    QSettings settings(settingsFile(), QSettings::IniFormat);

    // Cross-source lossless + rhythm-game companion lookup (strictly read-only): when playing a local
    // folder track (e.g. lossless FLAC / WAV), borrow exact osu!/Malody timing, Kiai, video & storyboard,
    // shifted by the measured cross-correlation audio offset so every borrowed asset stays locked in sync.
    std::optional<LibraryModel::CompanionChart> candidateComp;
    if (!isHttpStream) {
        const bool companionEnabled =
            settings.value(QStringLiteral("library/crossSourceCompanion"), true).toBool();
        if (companionEnabled && m_companionLibrary != nullptr && cur != nullptr && cur->videoPath.isEmpty() &&
            cur->storyboardPath.isEmpty()) {
            candidateComp =
                m_companionLibrary->findCompanionChartFor(path, cur->title, cur->artist, cur->duration);
        }
    }

    const QString alignCacheKey =
        candidateComp ? (path + QLatin1Char('#') +
                         QString::number(static_cast<qint64>(std::llround(cueStart * 1000.0))) +
                         QLatin1Char('|') + candidateComp->audioPath)
                      : QString();
    bool preAligned = false;
    bool preAlignedReliable = false;
    double preAlignedOffsetMs = 0.0;
    if (candidateComp && m_companionAlignCache.contains(alignCacheKey)) {
        const CompanionAlignEntry cachedAlign = m_companionAlignCache.value(alignCacheKey);
        preAligned = true;
        preAlignedReliable = cachedAlign.reliable;
        preAlignedOffsetMs = cachedAlign.offsetMs;
        if (cachedAlign.reliable) {
            const int shiftInt = static_cast<int>(std::llround(cachedAlign.offsetMs));
            m_companionSource = candidateComp->source;
            m_companionAudioPath = candidateComp->audioPath;
            m_companionVideoPath = candidateComp->videoPath;
            m_companionVideoOffsetMs = candidateComp->videoOffsetMs + shiftInt;
            m_companionStoryboardPath = candidateComp->storyboardPath;
            m_companionStoryboardOffsetMs = shiftInt;
        }
    }
    if (emitCompanionTrackChanged &&
        (m_companionSource != prevCompanionSource || m_companionVideoPath != prevCompanionVideo ||
         m_companionVideoOffsetMs != prevCompanionVideoOffset ||
         m_companionStoryboardPath != prevCompanionSb ||
         m_companionStoryboardOffsetMs != prevCompanionSbOffset)) {
        emit trackChanged();
    }

    // Check for user-calibrated manual Tap Tempo override for this track first.
    {
        const QString savedOverride =
            settings.value(QStringLiteral("beatOverrides/") + beatOverrideKey(path)).toString().trimmed();
        const QStringList parts = savedOverride.split(QLatin1Char(','));
        bool okBpm = false;
        bool okOff = false;
        const double ovBpm = parts.size() >= 2 ? parts[0].toDouble(&okBpm) : 0.0;
        const double ovOff = parts.size() >= 2 ? parts[1].toDouble(&okOff) : 0.0;
        if (okBpm && okOff && ovBpm >= 40.0 && ovBpm <= 300.0) {
            m_hasManualBeatOverride = true;
            m_beatTimingPoints = {QVariantMap{{QStringLiteral("timeMs"), ovOff},
                                              {QStringLiteral("beatLengthMs"), 60000.0 / ovBpm},
                                              {QStringLiteral("meter"), 4}}};
            emit beatTimingPointsChanged();
        } else {
            m_hasManualBeatOverride = false;
        }
    }

    const QString timingCacheKey = path + QLatin1Char('#') +
                                   QString::number(static_cast<qint64>(std::llround(cueStart * 1000.0))) +
                                   QLatin1Char('|') + (candidateComp ? candidateComp->audioPath : QString());
    const bool hasCachedTiming = m_hasManualBeatOverride || m_beatTimingCache.contains(timingCacheKey);
    if (!m_hasManualBeatOverride) {
        if (m_beatTimingCache.contains(timingCacheKey)) {
            m_beatTimingPoints = m_beatTimingCache.value(timingCacheKey);
            emit beatTimingPointsChanged();
        } else if (!m_beatTimingPoints.isEmpty()) {
            m_beatTimingPoints.clear();
            emit beatTimingPointsChanged();
        }
    }

    const std::filesystem::path dbPath =
        isHttpStream ? std::filesystem::path{} : libraryDbPathFor(m_companionLibrary.data());
    const std::string normPath = isHttpStream ? std::string{} : normalizePathKey(path);
    const std::string gridCacheKey = beatGridCacheKeyFor(path, cueStart, cueEnd);
    const std::string streamProxyUtf8 = isHttpStream ? m_streamHttpProxyUrl.toStdString() : std::string{};
    const double hintBpm =
        (cur != nullptr && std::isfinite(cur->hintBpm) && cur->hintBpm >= 40.0 && cur->hintBpm <= 300.0)
            ? cur->hintBpm
            : 0.0;

    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_beatTimingCancel = cancel;
    const std::filesystem::path audioFsPath(path.toStdWString());
    const std::filesystem::path chartFsPath =
        (!isHttpStream && candidateComp && !(preAligned && !preAlignedReliable))
            ? std::filesystem::path(candidateComp->audioPath.toStdWString())
            : audioFsPath;
    QPointer<PlaybackController> self(this);
    QThreadPool::globalInstance()->start([self, gen, cancel, isHttpStream, streamProxyUtf8, hintBpm, path,
                                          audioFsPath, chartFsPath, cueStart, cueEnd, timingCacheKey,
                                          hasCachedTiming, dbPath, normPath, gridCacheKey, candidateComp,
                                          alignCacheKey, preAligned, preAlignedReliable, preAlignedOffsetMs] {
        std::int64_t fileMtime = 0;
        std::int64_t fileSize = 0;
        if (!isHttpStream) {
            const QFileInfo fi(path);
            if (fi.exists()) {
                fileMtime = fi.lastModified().toSecsSinceEpoch();
                fileSize = fi.size();
            }
        }
        sources::OsuBeatmapTimingData timingAndKiai;
        if (!isHttpStream) {
            timingAndKiai = sources::findOsuTimingAndKiaiForAudio(audioFsPath);
        }
        bool usedCompanionChart = preAligned && preAlignedReliable;
        double companionShiftMs = preAlignedReliable ? preAlignedOffsetMs : 0.0;
        bool companionAligned = preAligned;
        bool computedAlignment = false;
        auto ensureCompanionAligned = [&]() -> bool {
            if (companionAligned || chartFsPath == audioFsPath) {
                return usedCompanionChart;
            }
            companionAligned = true;
            computedAlignment = true;
            const auto align = audio::alignAudioOffsetMs(audioFsPath, chartFsPath, cancel.get(), cueStart);
            if (align.reliable) {
                companionShiftMs = align.offsetMs;
                usedCompanionChart = true;
            }
            return usedCompanionChart;
        };

        // Always align when a companion chart carries borrowed visuals (video or storyboard) so
        // videoOffsetMs and storyboardOffsetMs stay locked to the local recording even if timing is cached.
        if (candidateComp &&
            (!candidateComp->videoPath.isEmpty() || !candidateComp->storyboardPath.isEmpty()) &&
            chartFsPath != audioFsPath) {
            (void)ensureCompanionAligned();
        }

        if (timingAndKiai.timingPoints.empty() && chartFsPath != audioFsPath) {
            if (auto compTiming = sources::findOsuTimingAndKiaiForAudio(chartFsPath);
                !compTiming.timingPoints.empty() && ensureCompanionAligned()) {
                for (auto& tp : compTiming.timingPoints) {
                    tp.timeMs += companionShiftMs;
                }
                const double shiftSec = companionShiftMs * 0.001;
                for (auto& iv : compTiming.kiai) {
                    iv.startSec = std::max(0.0, iv.startSec + shiftSec);
                    iv.endSec = std::max(iv.startSec, iv.endSec + shiftSec);
                }
                timingAndKiai = std::move(compTiming);
            }
        }
        std::vector<std::pair<double, double>> intervals;
        intervals.reserve(timingAndKiai.kiai.size());
        for (const auto& iv : timingAndKiai.kiai) {
            intervals.emplace_back(iv.startSec, iv.endSec);
        }

        QVariantList beatPoints;
        bool computedBeatPoints = false;
        double analyzedPrimaryBpm = 0.0;
        if (!hasCachedTiming) {
            if (!timingAndKiai.timingPoints.empty()) {
                beatPoints.reserve(static_cast<qsizetype>(timingAndKiai.timingPoints.size()));
                for (const auto& tp : timingAndKiai.timingPoints) {
                    beatPoints.append(QVariantMap{{QStringLiteral("timeMs"), tp.timeMs},
                                                  {QStringLiteral("beatLengthMs"), tp.beatLengthMs},
                                                  {QStringLiteral("meter"), tp.meter}});
                }
                if (usedCompanionChart && timingAndKiai.timingPoints.front().beatLengthMs >= 200.0 &&
                    timingAndKiai.timingPoints.front().beatLengthMs <= 1500.0) {
                    analyzedPrimaryBpm = 60000.0 / timingAndKiai.timingPoints.front().beatLengthMs;
                    if (auto db = library::LibraryDatabase::open(dbPath)) {
                        (void)db->backfillTrackBpm(normPath, cueStart, analyzedPrimaryBpm);
                    }
                }
                computedBeatPoints = true;
            } else if (!isHttpStream) {
                if (auto malodyPts = sources::findMalodyTimingPointsForAudio(audioFsPath);
                    !malodyPts.empty()) {
                    beatPoints.reserve(static_cast<qsizetype>(malodyPts.size()));
                    for (const auto& tp : malodyPts) {
                        beatPoints.append(QVariantMap{{QStringLiteral("timeMs"), tp.timeMs},
                                                      {QStringLiteral("beatLengthMs"), tp.beatLengthMs},
                                                      {QStringLiteral("meter"), tp.meter}});
                    }
                    computedBeatPoints = true;
                } else if (chartFsPath != audioFsPath) {
                    if (auto compMalody = sources::findMalodyTimingPointsForAudio(chartFsPath);
                        !compMalody.empty() && ensureCompanionAligned()) {
                        beatPoints.reserve(static_cast<qsizetype>(compMalody.size()));
                        for (const auto& tp : compMalody) {
                            beatPoints.append(
                                QVariantMap{{QStringLiteral("timeMs"), tp.timeMs + companionShiftMs},
                                            {QStringLiteral("beatLengthMs"), tp.beatLengthMs},
                                            {QStringLiteral("meter"), tp.meter}});
                        }
                        if (compMalody.front().beatLengthMs >= 200.0 &&
                            compMalody.front().beatLengthMs <= 1500.0) {
                            analyzedPrimaryBpm = 60000.0 / compMalody.front().beatLengthMs;
                            if (auto db = library::LibraryDatabase::open(dbPath)) {
                                (void)db->backfillTrackBpm(normPath, cueStart, analyzedPrimaryBpm);
                            }
                        }
                        computedBeatPoints = true;
                    }
                }
            }
            if (!computedBeatPoints && !cancel->load(std::memory_order_relaxed)) {
                bool loadedFromDb = false;
                if (!isHttpStream && fileMtime != 0 && fileSize > 0) {
                    if (auto db = library::LibraryDatabase::open(dbPath)) {
                        if (auto cached = db->loadBeatGrid(gridCacheKey);
                            cached && cached->fileMtime == fileMtime && cached->fileSize == fileSize &&
                            cached->algoVersion == audio::kBeatGridAlgoVersion) {
                            beatPoints = deserializeBeatSegments(cached->segmentsBlob);
                            if (cached->primaryBpm >= 40.0 && cached->primaryBpm <= 300.0) {
                                analyzedPrimaryBpm = cached->primaryBpm;
                            }
                            loadedFromDb = true;
                        }
                    }
                }
                if (!loadedFromDb && !cancel->load(std::memory_order_relaxed)) {
                    if (isHttpStream) {
                        // Never fire a redundant full-file HTTP download for BPM analysis while streaming:
                        // use catalog hintBpm immediately if available; full local beat-grid runs once the
                        // stream cache commits the file to SSD via onOnlineStreamCached().
                        if (hintBpm >= 40.0 && hintBpm <= 300.0) {
                            analyzedPrimaryBpm = hintBpm;
                            beatPoints.append(QVariantMap{{QStringLiteral("timeMs"), 0.0},
                                                          {QStringLiteral("beatLengthMs"), 60000.0 / hintBpm},
                                                          {QStringLiteral("meter"), 4}});
                        }
                    } else if (const auto grid = audio::estimateBeatGrid(
                                   audioFsPath, cueStart, cueEnd, cancel.get(), streamProxyUtf8, hintBpm);
                               grid) {
                        if (grid->beatLengthMs >= 200.0 && grid->beatLengthMs <= 1350.0 &&
                            grid->confidence >= 0.08) {
                            analyzedPrimaryBpm = 60000.0 / grid->beatLengthMs;
                            if (!grid->segments.empty()) {
                                beatPoints.reserve(static_cast<qsizetype>(grid->segments.size()));
                                for (const auto& seg : grid->segments) {
                                    beatPoints.append(
                                        QVariantMap{{QStringLiteral("timeMs"), seg.timeMs},
                                                    {QStringLiteral("beatLengthMs"), seg.beatLengthMs},
                                                    {QStringLiteral("meter"), seg.meter}});
                                }
                            } else {
                                beatPoints.append(
                                    QVariantMap{{QStringLiteral("timeMs"), grid->offsetMs},
                                                {QStringLiteral("beatLengthMs"), grid->beatLengthMs},
                                                {QStringLiteral("meter"), 4}});
                            }
                        }
                        if (!cancel->load(std::memory_order_relaxed) && fileMtime != 0 && fileSize > 0) {
                            if (auto db = library::LibraryDatabase::open(dbPath)) {
                                const library::BeatGridCacheEntry entry{
                                    .fileMtime = fileMtime,
                                    .fileSize = fileSize,
                                    .algoVersion = audio::kBeatGridAlgoVersion,
                                    .primaryBpm = analyzedPrimaryBpm,
                                    .confidence = grid->confidence,
                                    .segmentsBlob = serializeBeatSegments(beatPoints),
                                };
                                (void)db->saveBeatGrid(gridCacheKey, entry);
                                if (analyzedPrimaryBpm >= 40.0 && analyzedPrimaryBpm <= 300.0) {
                                    (void)db->backfillTrackBpm(normPath, cueStart, analyzedPrimaryBpm);
                                }
                            }
                        }
                    }
                }
                computedBeatPoints = true;
            }
        }

        sources::OsuBeatmapHitsounds beatmapHits;
        if (!isHttpStream) {
            beatmapHits = sources::findOsuBeatmapHitsoundsForAudio(audioFsPath);
        }
        double hitShiftSec = 0.0;
        if (beatmapHits.events.empty() && chartFsPath != audioFsPath && ensureCompanionAligned()) {
            beatmapHits = sources::findOsuBeatmapHitsoundsForAudio(chartFsPath);
            hitShiftSec = companionShiftMs * 0.001;
        }
        std::vector<audio::HitsoundSynth::Event> hitEvents;
        hitEvents.reserve(beatmapHits.events.size());
        for (const auto& h : beatmapHits.events) {
            const double shifted = h.timeSeconds + hitShiftSec;
            if (shifted >= 0.0) {
                hitEvents.push_back({shifted, h.mask, h.volume, h.sampleIds, h.customFileSampleId});
            }
        }
        std::vector<audio::HitsoundSynth::SampleBuffer> customSamples;
        bool hasCustom = false;
        if (beatmapHits.hasCustomSamples && !beatmapHits.sampleFiles.empty()) {
            constexpr std::size_t kMaxTotalSamples = (32ull * 1024 * 1024) / sizeof(double);
            std::size_t totalDecoded = 0;
            customSamples.reserve(beatmapHits.sampleFiles.size());
            for (const auto& samplePath : beatmapHits.sampleFiles) {
                if (totalDecoded >= kMaxTotalSamples) {
                    customSamples.push_back({});
                    continue;
                }
                auto buf = audio::decodeHitsoundSample(samplePath);
                if (totalDecoded + buf.mono.size() > kMaxTotalSamples) {
                    buf.mono.resize(kMaxTotalSamples - totalDecoded);
                }
                totalDecoded += buf.mono.size();
                customSamples.push_back(std::move(buf));
            }
            hasCustom = !customSamples.empty();
        }
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, path, cueStart, timingCacheKey, computedBeatPoints, analyzedPrimaryBpm, candidateComp,
             alignCacheKey, computedAlignment, usedCompanionChart, companionShiftMs,
             beatPoints = std::move(beatPoints), intervals = std::move(intervals),
             hitEvents = std::move(hitEvents), customSamples = std::move(customSamples),
             hasCustom]() mutable {
                if (!self || gen != self->m_kiaiGeneration) {
                    return;
                }
                if (computedAlignment && !alignCacheKey.isEmpty()) {
                    if (self->m_companionAlignCache.size() >= 256) {
                        self->m_companionAlignCache.clear();
                    }
                    self->m_companionAlignCache.insert(
                        alignCacheKey, CompanionAlignEntry{usedCompanionChart, companionShiftMs});
                    if (usedCompanionChart && candidateComp) {
                        const int shiftInt = static_cast<int>(std::llround(companionShiftMs));
                        const int alignedVideoOff = candidateComp->videoOffsetMs + shiftInt;
                        const bool compChanged =
                            self->m_companionSource != candidateComp->source ||
                            self->m_companionAudioPath != candidateComp->audioPath ||
                            self->m_companionVideoPath != candidateComp->videoPath ||
                            self->m_companionVideoOffsetMs != alignedVideoOff ||
                            self->m_companionStoryboardPath != candidateComp->storyboardPath ||
                            self->m_companionStoryboardOffsetMs != shiftInt;
                        self->m_companionSource = candidateComp->source;
                        self->m_companionAudioPath = candidateComp->audioPath;
                        self->m_companionVideoPath = candidateComp->videoPath;
                        self->m_companionVideoOffsetMs = alignedVideoOff;
                        self->m_companionStoryboardPath = candidateComp->storyboardPath;
                        self->m_companionStoryboardOffsetMs = shiftInt;
                        if (compChanged) {
                            emit self->trackChanged();
                        }
                    }
                }
                if (computedBeatPoints) {
                    if (self->m_beatTimingCache.size() >= 64) {
                        self->m_beatTimingCache.clear();
                    }
                    self->m_beatTimingCache.insert(timingCacheKey, beatPoints);
                    self->m_beatTimingPoints = std::move(beatPoints);
                    emit self->beatTimingPointsChanged();
                }
                if (analyzedPrimaryBpm >= 40.0 && analyzedPrimaryBpm <= 300.0 && self->m_companionLibrary) {
                    self->m_companionLibrary->updateTrackBpm(path, cueStart, analyzedPrimaryBpm);
                }
                self->m_chartKiaiIntervals = std::move(intervals);
                self->rebuildEffectiveKiaiIntervals();

                const bool hasHits = !hitEvents.empty();
                self->m_hasHitsounds = hasHits;
                self->m_hasBeatmapHitsoundSamples = hasHits && hasCustom;
                emit self->hitsoundChanged();
                if (hasHits) {
                    QMetaObject::invokeMethod(
                        self->m_engine,
                        [e = self->m_engine, evs = std::move(hitEvents),
                         samps = std::move(customSamples)]() mutable {
                            e->setHitsoundBank(std::move(evs), std::move(samps));
                        },
                        Qt::QueuedConnection);
                }
            },
            Qt::QueuedConnection);
    });
}

void PlaybackController::updateTrackWaveformAsync() {
    const std::uint64_t gen = ++m_waveformGeneration;
    if (m_waveformCancel) {
        m_waveformCancel->store(true, std::memory_order_relaxed);
    }
    const Track* cur = current();
    if (cur == nullptr || cur->path.isEmpty()) {
        if (!m_trackWaveform.isEmpty()) {
            m_trackWaveform.clear();
            emit trackWaveformChanged();
        }
        return;
    }

    const QString cacheKey = cur->path + QLatin1Char('#') +
                             QString::number(static_cast<qint64>(std::llround(cur->cueStart * 1000.0)));
    if (const auto cached = m_waveformCache.constFind(cacheKey); cached != m_waveformCache.constEnd()) {
        m_trackWaveform = cached.value();
        emit trackWaveformChanged();
        rebuildEffectiveKiaiIntervals();
        return;
    }

    if (!m_trackWaveform.isEmpty()) {
        m_trackWaveform.clear();
        emit trackWaveformChanged();
    }

    // Never issue a redundant full-file HTTP download for waveform extraction while streaming:
    // onOnlineStreamCached() extracts the waveform from SSD as soon as the stream finishes caching.
    if (audio::Decoder::isStreamUrl(cur->path.toStdString())) {
        return;
    }

    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_waveformCancel = cancel;
    const std::filesystem::path fsPath(cur->path.toStdWString());
    const double cueStart = cur->cueStart;
    const double cueEnd = cur->cueEnd;
    const std::string proxyUtf8 = m_streamHttpProxyUrl.toUtf8().toStdString();
    QPointer<PlaybackController> self(this);
    QThreadPool::globalInstance()->start([self, gen, cancel, fsPath, cueStart, cueEnd, proxyUtf8, cacheKey] {
        auto peaks = audio::extractWaveformPeaks(fsPath, 96, cueStart, cueEnd, cancel.get(), proxyUtf8);
        if (!self || !peaks || peaks->empty()) {
            return;
        }
        QVariantList list;
        list.reserve(static_cast<qsizetype>(peaks->size()));
        for (float v : *peaks) {
            list.append(static_cast<double>(v));
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, cacheKey, list = std::move(list)]() mutable {
                if (!self || gen != self->m_waveformGeneration) {
                    return;
                }
                if (self->m_waveformCache.size() >= 32) {
                    self->m_waveformCache.clear();
                }
                self->m_waveformCache.insert(cacheKey, list);
                self->m_trackWaveform = std::move(list);
                emit self->trackWaveformChanged();
                self->rebuildEffectiveKiaiIntervals();
            },
            Qt::QueuedConnection);
    });
}

void PlaybackController::loadWaveformFromLocalFile(const QString& localPath) {
    const Track* cur = current();
    const QString trimmed = localPath.trimmed();
    if (cur == nullptr || trimmed.isEmpty() || !QFileInfo::exists(trimmed)) {
        return;
    }
    const std::uint64_t gen = ++m_waveformGeneration;
    if (m_waveformCancel) {
        m_waveformCancel->store(true, std::memory_order_relaxed);
    }
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_waveformCancel = cancel;
    const QString cacheKey = cur->path + QLatin1Char('#') +
                             QString::number(static_cast<qint64>(std::llround(cur->cueStart * 1000.0)));
    const std::filesystem::path fsPath(trimmed.toStdWString());
    QPointer<PlaybackController> self(this);
    QThreadPool::globalInstance()->start([self, gen, cancel, fsPath, cacheKey] {
        auto peaks = audio::extractWaveformPeaks(fsPath, 96, 0.0, -1.0, cancel.get());
        if (!self || !peaks || peaks->empty()) {
            return;
        }
        QVariantList list;
        list.reserve(static_cast<qsizetype>(peaks->size()));
        for (float v : *peaks) {
            list.append(static_cast<double>(v));
        }
        QMetaObject::invokeMethod(
            self,
            [self, gen, cacheKey, list = std::move(list)]() mutable {
                if (!self || gen != self->m_waveformGeneration) {
                    return;
                }
                if (self->m_waveformCache.size() >= 32) {
                    self->m_waveformCache.clear();
                }
                self->m_waveformCache.insert(cacheKey, list);
                self->m_trackWaveform = std::move(list);
                emit self->trackWaveformChanged();
                self->rebuildEffectiveKiaiIntervals();
            },
            Qt::QueuedConnection);
    });
}

void PlaybackController::apply(const State& state) {
    if (state.generation != m_generation) {
        return; // a snapshot from the queue that was just replaced
    }
    const bool hadTrack = m_state.index >= 0;
    const bool newTrack = state.index != m_state.index || state.generation != m_state.generation ||
                          state.liveStreamTitle != m_state.liveStreamTitle;
    const bool staleSeekSnapshot = !newTrack && (state.seekSeq < m_pendingSeekSeq);
    const double effectivePosition = staleSeekSnapshot ? m_state.position : state.position;
    const bool wasBuffering = m_buffering;
    if (m_buffering && (state.playing || !state.error.isEmpty() || state.queueEnded)) {
        m_buffering = false;
    }
    const bool newState = state.playing != m_state.playing || state.duration != m_state.duration ||
                          state.liveStream != m_state.liveStream || m_buffering != wasBuffering ||
                          state.formatText != m_state.formatText ||
                          state.outputDevice != m_state.outputDevice ||
                          state.secondaryOutputDevice != m_state.secondaryOutputDevice ||
                          state.secondaryOutputError != m_state.secondaryOutputError ||
                          state.bitPerfect != m_state.bitPerfect || state.signalPath != m_state.signalPath ||
                          state.error != m_state.error;
    const bool newErrorArrived = !state.error.isEmpty() && state.error != m_state.error;
    const bool moved = !staleSeekSnapshot && (state.position != m_state.position);
    const bool newModes = state.shuffle != m_state.shuffle || state.repeat != m_state.repeat;
    const bool newUpNext = state.upNext != m_state.upNext;
    m_state = state;
    if (staleSeekSnapshot) {
        m_state.position = effectivePosition;
    }
    if (m_clock && !staleSeekSnapshot) {
        audio::ClockSnapshot snap;
        snap.trackIndex = state.index;
        snap.sourceSeconds = state.position;
        snap.durationSeconds = state.duration;
        snap.hostTimeSeconds = state.clockHostSeconds > 0.0 ? state.clockHostSeconds
                                                            : audio::PlaybackClock::monotonicHostSeconds();
        snap.rate = state.clockRate > 0.0 ? state.clockRate : m_speed;
        snap.playing = state.playing;
        // Clear bit 63 so engine generations can never collide with UI seek generations.
        snap.generation =
            ((static_cast<std::uint64_t>(state.generation) << 32) ^ state.clockGeneration) & ~(1ULL << 63);
        m_clock->publish(snap);
    }

    if (newTrack) {
        m_pendingSeekSeq = std::max(m_pendingSeekSeq, state.seekSeq);
        clearLoop();
        updateCoverAccentAsync();
        updateKiaiIntervalsAsync(/*emitCompanionTrackChanged=*/false);
        updateTrackWaveformAsync();
        if (m_rememberTrackSpeed) {
            const QString path = currentPath();
            if (!path.isEmpty()) {
                m_restoringTrackSpeed = true;
                setSpeed(UserLibrary::trackSpeed(path));
                setPitchSemitones(UserLibrary::trackPitchSemitones(path));
                m_restoringTrackSpeed = false;
            }
        }
        if (hadTrack && m_sleepAfterTrack && state.playing) {
            m_sleepAfterTrack = false;
            emit sleepTimerChanged();
            QMetaObject::invokeMethod(m_engine, [e = m_engine] { e->pausePlayback(); }, Qt::QueuedConnection);
        }
        emit trackChanged();
    }
    if (newState || newTrack) {
        emit stateChanged();
    }
    if (moved) {
        emit positionChanged();
        if (m_loopA >= 0.0 && m_loopB > m_loopA + 0.25 && state.playing) {
            const double resetMargin = std::min(0.15, (m_loopB - m_loopA) * 0.35);
            if (state.position < m_loopB - resetMargin) {
                m_loopWrapping = false;
            } else if (state.position >= m_loopB && !m_loopWrapping) {
                m_loopWrapping = true;
                ++m_loopPassCount;
                if (m_loopAutoStep && m_speed < m_loopStepTargetSpeed - 0.005) {
                    setSpeed(nextPracticeSpeed(m_speed, m_loopStepIncrement, m_loopStepTargetSpeed));
                }
                emit loopChanged();
                seek(m_loopA);
            }
        }
    }
    if (m_pendingSeekOnStreamReady > 0.5 && state.generation == m_pendingSeekGeneration && state.playing &&
        !state.liveStream && state.duration > 1.0) {
        const double target = std::min(m_pendingSeekOnStreamReady, std::max(0.0, state.duration - 1.0));
        m_pendingSeekOnStreamReady = -1.0;
        m_pendingSeekGeneration = -1;
        if (target > 0.5) {
            seek(target);
        }
    }
    if (m_kiaiSource.isEmpty() && !m_trackWaveform.isEmpty() && state.duration >= 35.0) {
        rebuildEffectiveKiaiIntervals();
    }
    if ((moved || newState) && !m_kiaiIntervals.empty()) {
        bool nextKiai = false;
        if (state.playing) {
            auto it =
                std::upper_bound(m_kiaiIntervals.begin(), m_kiaiIntervals.end(), state.position,
                                 [](double p, const std::pair<double, double>& iv) { return p < iv.first; });
            if (it != m_kiaiIntervals.begin()) {
                --it;
                nextKiai = (state.position >= it->first && state.position < it->second);
            }
        }
        if (nextKiai != m_kiaiActive) {
            m_kiaiActive = nextKiai;
            emit kiaiChanged();
        }
    }
    if (newModes) {
        emit modesChanged();
    }
    if (newUpNext || newTrack) {
        emit upNextChanged();
    }
    if (state.queueEnded) {
        emit queueEnded();
    }
    if (newErrorArrived &&
        (audio::Decoder::isStreamUrl(currentPath().toStdString()) || m_isOnlineStreamCached)) {
        emit streamOpenFailed(currentPath(), state.error);
    }
    if (m_spectrumEnabled && !state.spectrum.empty()) {
        if (m_spectrum.size() != static_cast<qsizetype>(state.spectrum.size())) {
            m_spectrum.resize(static_cast<qsizetype>(state.spectrum.size()));
        }
        for (std::size_t i = 0; i < state.spectrum.size(); ++i) {
            m_spectrum[static_cast<qsizetype>(i)] = static_cast<double>(state.spectrum[i]);
        }
        if (!state.oscilloscope.empty()) {
            if (m_oscilloscope.size() != static_cast<qsizetype>(state.oscilloscope.size())) {
                m_oscilloscope.resize(static_cast<qsizetype>(state.oscilloscope.size()));
            }
            for (std::size_t i = 0; i < state.oscilloscope.size(); ++i) {
                m_oscilloscope[static_cast<qsizetype>(i)] = static_cast<double>(state.oscilloscope[i]);
            }
        }
        emit spectrumChanged();
    }

    auto linearToNorm = [](float linear) noexcept -> double {
        if (linear <= 0.001f) {
            return 0.0;
        }
        const double db = 20.0 * std::log10(static_cast<double>(linear));
        return std::clamp((db + 60.0) / 60.0, 0.0, 1.0);
    };
    const double nextLPeak = state.playing ? linearToNorm(state.levelPeakL) : 0.0;
    const double nextRPeak = state.playing ? linearToNorm(state.levelPeakR) : 0.0;
    const double nextLRms = state.playing ? linearToNorm(state.levelRmsL) : 0.0;
    const double nextRRms = state.playing ? linearToNorm(state.levelRmsR) : 0.0;
    const float maxPeak = std::max(state.levelPeakL, state.levelPeakR);
    const float maxRms = std::max(state.levelRmsL, state.levelRmsR);
    const double nextPeakDb = (state.playing && maxPeak > 0.001f)
                                  ? std::max(-60.0, 20.0 * std::log10(static_cast<double>(maxPeak)))
                                  : -60.0;
    const double nextRmsDb = (state.playing && maxRms > 0.001f)
                                 ? std::max(-60.0, 20.0 * std::log10(static_cast<double>(maxRms)))
                                 : -60.0;
    const double nextCrestDb =
        (state.playing && maxRms > 0.001f) ? std::clamp(nextPeakDb - nextRmsDb, 0.0, 30.0) : 0.0;
    const double nextCorr =
        state.playing ? std::clamp(static_cast<double>(state.levelCorrelation), -1.0, 1.0) : 0.0;
    if (std::abs(nextLPeak - m_meterLeftPeak) > 0.002 || std::abs(nextRPeak - m_meterRightPeak) > 0.002 ||
        std::abs(nextLRms - m_meterLeftRms) > 0.002 || std::abs(nextRRms - m_meterRightRms) > 0.002 ||
        std::abs(nextPeakDb - m_meterPeakDb) > 0.05 || std::abs(nextCorr - m_meterCorrelation) > 0.01 ||
        std::abs(nextCrestDb - m_meterCrestDb) > 0.1) {
        m_meterLeftPeak = nextLPeak;
        m_meterRightPeak = nextRPeak;
        m_meterLeftRms = nextLRms;
        m_meterRightRms = nextRRms;
        m_meterPeakDb = nextPeakDb;
        m_meterCorrelation = nextCorr;
        m_meterCrestDb = nextCrestDb;
        emit meterChanged();
    }
}

namespace {

QString abxModeDisplayLabel(const QString& mode) {
    if (mode == QStringLiteral("dsp")) {
        return QStringLiteral("Current DSP vs Bit-Perfect Bypass");
    }
    if (mode == QStringLiteral("dither")) {
        return QStringLiteral("16-bit Truncation vs Psychoacoustic Shaped Dither");
    }
    if (mode == QStringLiteral("upsample")) {
        return QStringLiteral("Native Sample Rate vs 2x soxr VHQ Upsampling");
    }
    return QStringLiteral("Rubber Band R3 vs Signalsmith Stretch");
}

} // namespace

QVariantMap PlaybackController::abxState() const {
    const audio::AbxSummary s = m_abxSession->summary();
    QVariantList trialList;
    if (s.finished) {
        trialList.reserve(static_cast<qsizetype>(s.trials.size()));
        for (const audio::AbxTrial& t : s.trials) {
            trialList.append(QVariantMap{{QStringLiteral("xIsB"), t.xIsB},
                                         {QStringLiteral("guessedB"), t.guessedB},
                                         {QStringLiteral("correct"), t.correct()}});
        }
    }
    return QVariantMap{{QStringLiteral("active"), m_abxSession->isActive()},
                       {QStringLiteral("finished"), s.finished},
                       {QStringLiteral("mode"), m_abxMode},
                       {QStringLiteral("choice"), m_abxChoice},
                       {QStringLiteral("currentTrial"),
                        s.finished ? s.totalTrials : (m_abxSession->currentTrialIndex() + 1)},
                       {QStringLiteral("totalTrials"), s.totalTrials},
                       {QStringLiteral("completedTrials"), s.completedTrials},
                       {QStringLiteral("correctCount"), s.finished ? s.correctCount : 0},
                       {QStringLiteral("pValue"), s.pValue},
                       {QStringLiteral("significant"), s.significant},
                       {QStringLiteral("trials"), trialList}};
}

void PlaybackController::applyAbxAudioChoice() {
    if (!m_abxSession->isActive() || m_abxSession->isFinished()) {
        return;
    }
    audio::AbxSlot slot = audio::AbxSlot::X;
    if (m_abxChoice == QStringLiteral("A")) {
        slot = audio::AbxSlot::A;
    } else if (m_abxChoice == QStringLiteral("B")) {
        slot = audio::AbxSlot::B;
    }
    const bool useB = m_abxSession->slotUsesB(slot);
    m_abxOverrideActive = true;

    if (m_abxMode == QStringLiteral("dsp")) {
        if (useB) {
            // B = pure bit-perfect bypass of user DSP chain
            audio::EqSettings flat = *m_eqSettings;
            flat.enabled = false;
            const audio::SpatialSettings bypassSpatial{
                audio::CrossfeedPreset::Off,   0.0, false, false, 1.0, false,
                audio::NightDynamicsMode::Off, 0.0};
            const audio::ConvolverSettings bypassConv{false, {}, 1.0, 0.0};
            QMetaObject::invokeMethod(
                m_engine,
                [e = m_engine, flat, bypassSpatial, bypassConv] {
                    e->setEqualizer(flat);
                    e->setSpatial(bypassSpatial);
                    e->setConvolver(bypassConv);
                    e->setDither(QStringLiteral("off"), 0);
                    e->setTargetSampleRate(0);
                },
                Qt::QueuedConnection);
        } else {
            // A = user's current DSP chain
            restoreAbxAudioState();
            m_abxOverrideActive = true;
        }
    } else if (m_abxMode == QStringLiteral("dither")) {
        const QString dMode = useB ? QStringLiteral("shaped") : QStringLiteral("off");
        QMetaObject::invokeMethod(
            m_engine, [e = m_engine, dMode] { e->setDither(dMode, 16); }, Qt::QueuedConnection);
    } else if (m_abxMode == QStringLiteral("upsample")) {
        const int targetRate = useB ? -2 : 0;
        QMetaObject::invokeMethod(
            m_engine, [e = m_engine, targetRate] { e->setTargetSampleRate(targetRate); },
            Qt::QueuedConnection);
    } else {
        // Default: "stretch" (A = Rubber Band R3, B = Signalsmith Stretch at engaged speed)
        const double testSpeed = std::abs(m_speed - 1.0) < 0.005 ? 1.20 : m_speed;
        const QString algo = useB ? QStringLiteral("signalsmith") : QStringLiteral("rubberband");
        QMetaObject::invokeMethod(
            m_engine,
            [e = m_engine, testSpeed, algo] {
                e->setPreservePitch(true);
                e->setSpeed(testSpeed);
                e->setStretchAlgorithm(algo);
            },
            Qt::QueuedConnection);
    }
}

void PlaybackController::restoreAbxAudioState() {
    if (!m_abxOverrideActive) {
        return;
    }
    m_abxOverrideActive = false;
    const audio::EqSettings eqSnap = *m_eqSettings;
    const double volumeAttenDb = std::clamp((1.0 - m_volume) * kVolumeRangeDb, 0.0, 50.0);
    const audio::SpatialSettings spatialSnap{toCrossfeedPreset(m_crossfeedPreset),
                                             m_balance,
                                             m_monoDownmix,
                                             m_swapChannels,
                                             m_stereoWidth,
                                             m_vocalRemover,
                                             toNightDynamicsMode(m_nightDynamics),
                                             m_tubeWarmth,
                                             toMonitorMode(m_monitorMode),
                                             m_monoBassHz,
                                             m_channelDelayMs,
                                             m_loudnessCompensation,
                                             volumeAttenDb,
                                             m_subsonicFilter,
                                             m_tiltDb,
                                             m_channelTrimDb,
                                             m_cdDeEmphasis,
                                             m_vocalReduction};
    const audio::ConvolverSettings convSnap{m_convolverEnabled,
                                            m_convolverIrPath.isEmpty()
                                                ? std::filesystem::path()
                                                : std::filesystem::path(m_convolverIrPath.toStdWString()),
                                            m_convolverWetMix, 0.0};
    const QString ditherMode = m_ditherMode;
    const int ditherBits = m_ditherBits;
    const int targetRate = m_targetSampleRate;
    const double speed = m_speed;
    const bool preserve = m_preservePitch;
    const QString algo = m_stretchAlgorithm;
    QMetaObject::invokeMethod(
        m_engine,
        [e = m_engine, eqSnap, spatialSnap, convSnap, ditherMode, ditherBits, targetRate, speed, preserve,
         algo] {
            e->setEqualizer(eqSnap);
            e->setSpatial(spatialSnap);
            e->setConvolver(convSnap);
            e->setDither(ditherMode, ditherBits);
            e->setTargetSampleRate(targetRate);
            e->setSpeed(speed);
            e->setPreservePitch(preserve);
            e->setStretchAlgorithm(algo);
        },
        Qt::QueuedConnection);
}

void PlaybackController::startAbx(const QString& mode, int totalTrials) {
    restoreAbxAudioState();
    if (mode == QStringLiteral("dsp") || mode == QStringLiteral("dither") ||
        mode == QStringLiteral("upsample")) {
        m_abxMode = mode;
    } else {
        m_abxMode = QStringLiteral("stretch");
    }
    m_abxSession->start(totalTrials);
    m_abxChoice = QStringLiteral("X");
    applyAbxAudioChoice();
    emit abxStateChanged();
}

void PlaybackController::selectAbxChoice(const QString& choice) {
    if (!m_abxSession->isActive() || m_abxSession->isFinished()) {
        return;
    }
    if (choice == QStringLiteral("A") || choice == QStringLiteral("B")) {
        m_abxChoice = choice;
    } else {
        m_abxChoice = QStringLiteral("X");
    }
    applyAbxAudioChoice();
    emit abxStateChanged();
}

void PlaybackController::submitAbxGuess(bool guessedB) {
    if (!m_abxSession->isActive() || m_abxSession->isFinished()) {
        return;
    }
    (void)m_abxSession->submitGuess(guessedB);
    if (m_abxSession->isFinished()) {
        restoreAbxAudioState();
    } else {
        m_abxChoice = QStringLiteral("X");
        applyAbxAudioChoice();
    }
    emit abxStateChanged();
}

void PlaybackController::stopAbx() {
    restoreAbxAudioState();
    m_abxSession->reset();
    m_abxChoice = QStringLiteral("X");
    emit abxStateChanged();
}

QString PlaybackController::formatAbxReport() const {
    const audio::AbxSummary s = m_abxSession->summary();
    const QString trackLabel =
        title().isEmpty() ? QString()
                          : (artist().isEmpty() ? title() : (artist() + QStringLiteral(" - ") + title()));
    return QString::fromStdString(audio::AbxSession::formatReport(
        abxModeDisplayLabel(m_abxMode).toStdString(), trackLabel.toStdString(), s));
}

void PlaybackController::copyAbxReport() const {
    if (auto* clipboard = QGuiApplication::clipboard()) {
        clipboard->setText(formatAbxReport());
    }
}

} // namespace opus::ui
