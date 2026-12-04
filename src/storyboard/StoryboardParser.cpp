// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/storyboard/StoryboardParser.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace opus::storyboard {

namespace {

constexpr std::uintmax_t kMaxStoryboardFileBytes = 64ull * 1024 * 1024;
constexpr std::size_t kMaxSprites = 100000;
constexpr std::size_t kMaxCommandsPerSprite = 32768;
constexpr std::size_t kMaxTotalCommands = 2500000;
constexpr int kMaxLoopIterations = 4096;

std::string_view stripBom(std::string_view s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB && static_cast<unsigned char>(s[2]) == 0xBF) {
        s.remove_prefix(3);
    }
    return s;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

std::string unquoteAndNormalizePath(std::string_view s) {
    s = trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        s = s.substr(1, s.size() - 2);
    }
    std::string out(s);
    for (char& c : out) {
        if (c == '\\') {
            c = '/';
        }
    }
    while (!out.empty() && out.front() == '/') {
        out.erase(out.begin());
    }
    return out;
}

bool parseDouble(std::string_view s, double& out) {
    s = trim(s);
    if (s.empty()) {
        return false;
    }
    const char* begin = s.data();
    const char* end = begin + s.size();
    const auto res = std::from_chars(begin, end, out);
    return res.ec == std::errc() && std::isfinite(out);
}

bool parseInt(std::string_view s, int& out) {
    s = trim(s);
    if (s.empty()) {
        return false;
    }
    const char* begin = s.data();
    const char* end = begin + s.size();
    const auto res = std::from_chars(begin, end, out);
    return res.ec == std::errc();
}

std::vector<std::string_view> splitCsv(std::string_view line) {
    std::vector<std::string_view> fields;
    fields.reserve(12);
    bool inQuotes = false;
    std::size_t start = 0;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char ch = line[i];
        if (ch == '"') {
            inQuotes = !inQuotes;
        } else if (ch == ',' && !inQuotes) {
            fields.push_back(line.substr(start, i - start));
            start = i + 1;
        }
    }
    fields.push_back(line.substr(start));
    return fields;
}

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

Layer parseLayer(std::string_view s) {
    const std::string low = lowerAscii(trim(s));
    if (low == "0" || low == "background") {
        return Layer::Background;
    }
    if (low == "1" || low == "fail") {
        return Layer::Fail;
    }
    if (low == "2" || low == "pass") {
        return Layer::Pass;
    }
    if (low == "3" || low == "foreground") {
        return Layer::Foreground;
    }
    if (low == "4" || low == "overlay") {
        return Layer::Overlay;
    }
    return Layer::Background;
}

Origin parseOrigin(std::string_view s) {
    const std::string low = lowerAscii(trim(s));
    if (low == "0" || low == "topleft") {
        return Origin::TopLeft;
    }
    if (low == "1" || low == "centre" || low == "center") {
        return Origin::Centre;
    }
    if (low == "2" || low == "centreleft" || low == "centerleft") {
        return Origin::CentreLeft;
    }
    if (low == "3" || low == "topright") {
        return Origin::TopRight;
    }
    if (low == "4" || low == "bottomcentre" || low == "bottomcenter") {
        return Origin::BottomCentre;
    }
    if (low == "5" || low == "topcentre" || low == "topcenter") {
        return Origin::TopCentre;
    }
    if (low == "7" || low == "centreright" || low == "centerright") {
        return Origin::CentreRight;
    }
    if (low == "8" || low == "bottomleft") {
        return Origin::BottomLeft;
    }
    if (low == "9" || low == "bottomright") {
        return Origin::BottomRight;
    }
    return Origin::Centre;
}

struct Variable {
    std::string key;
    std::string value;
};

void applyVariables(std::string& line, const std::vector<Variable>& vars) {
    if (vars.empty() || line.find('$') == std::string::npos) {
        return;
    }
    for (const Variable& v : vars) {
        std::size_t pos = 0;
        while ((pos = line.find(v.key, pos)) != std::string::npos) {
            line.replace(pos, v.key.size(), v.value);
            pos += v.value.size();
        }
    }
}

bool parseCommands(const std::vector<std::string_view>& fields, std::vector<Command>& outList) {
    if (fields.size() < 5) {
        return false;
    }
    const std::string_view code = trim(fields[0]);
    int easing = 0;
    double startMs = 0.0;
    (void)parseInt(fields[1], easing);
    if (!parseDouble(fields[2], startMs)) {
        return false;
    }
    double endMs = startMs;
    if (!trim(fields[3]).empty()) {
        (void)parseDouble(fields[3], endMs);
    }
    if (endMs < startMs) {
        endMs = startMs;
    }
    const double segDuration = endMs - startMs;

    auto emitScalarChain = [&](CommandType type) -> bool {
        std::vector<double> vals;
        vals.reserve(fields.size() - 4);
        for (std::size_t i = 4; i < fields.size(); ++i) {
            double v = 0.0;
            if (!parseDouble(fields[i], v)) {
                break;
            }
            vals.push_back(v);
        }
        if (vals.empty()) {
            return false;
        }
        if (vals.size() == 1) {
            Command cmd;
            cmd.type = type;
            cmd.easing = easing;
            cmd.startMs = startMs;
            cmd.endMs = endMs;
            cmd.sx = cmd.ex = vals[0];
            outList.push_back(cmd);
            return true;
        }
        for (std::size_t s = 0; s + 1 < vals.size(); ++s) {
            Command cmd;
            cmd.type = type;
            cmd.easing = easing;
            cmd.startMs = startMs + static_cast<double>(s) * segDuration;
            cmd.endMs = endMs + static_cast<double>(s) * segDuration;
            cmd.sx = vals[s];
            cmd.ex = vals[s + 1];
            outList.push_back(cmd);
        }
        return true;
    };

    auto emitPairChain = [&](CommandType type) -> bool {
        std::vector<std::pair<double, double>> vals;
        for (std::size_t i = 4; i + 1 < fields.size(); i += 2) {
            double x = 0.0;
            double y = 0.0;
            if (!parseDouble(fields[i], x) || !parseDouble(fields[i + 1], y)) {
                break;
            }
            vals.emplace_back(x, y);
        }
        if (vals.empty()) {
            return false;
        }
        if (vals.size() == 1) {
            Command cmd;
            cmd.type = type;
            cmd.easing = easing;
            cmd.startMs = startMs;
            cmd.endMs = endMs;
            cmd.sx = cmd.ex = vals[0].first;
            cmd.sy = cmd.ey = vals[0].second;
            outList.push_back(cmd);
            return true;
        }
        for (std::size_t s = 0; s + 1 < vals.size(); ++s) {
            Command cmd;
            cmd.type = type;
            cmd.easing = easing;
            cmd.startMs = startMs + static_cast<double>(s) * segDuration;
            cmd.endMs = endMs + static_cast<double>(s) * segDuration;
            cmd.sx = vals[s].first;
            cmd.sy = vals[s].second;
            cmd.ex = vals[s + 1].first;
            cmd.ey = vals[s + 1].second;
            outList.push_back(cmd);
        }
        return true;
    };

    auto emitTripleChain = [&](CommandType type) -> bool {
        struct Triple {
            double x, y, z;
        };
        std::vector<Triple> vals;
        for (std::size_t i = 4; i + 2 < fields.size(); i += 3) {
            double x = 0.0;
            double y = 0.0;
            double z = 0.0;
            if (!parseDouble(fields[i], x) || !parseDouble(fields[i + 1], y) ||
                !parseDouble(fields[i + 2], z)) {
                break;
            }
            vals.push_back({x, y, z});
        }
        if (vals.empty()) {
            return false;
        }
        if (vals.size() == 1) {
            Command cmd;
            cmd.type = type;
            cmd.easing = easing;
            cmd.startMs = startMs;
            cmd.endMs = endMs;
            cmd.sx = cmd.ex = vals[0].x;
            cmd.sy = cmd.ey = vals[0].y;
            cmd.sz = cmd.ez = vals[0].z;
            outList.push_back(cmd);
            return true;
        }
        for (std::size_t s = 0; s + 1 < vals.size(); ++s) {
            Command cmd;
            cmd.type = type;
            cmd.easing = easing;
            cmd.startMs = startMs + static_cast<double>(s) * segDuration;
            cmd.endMs = endMs + static_cast<double>(s) * segDuration;
            cmd.sx = vals[s].x;
            cmd.sy = vals[s].y;
            cmd.sz = vals[s].z;
            cmd.ex = vals[s + 1].x;
            cmd.ey = vals[s + 1].y;
            cmd.ez = vals[s + 1].z;
            outList.push_back(cmd);
        }
        return true;
    };

    if (code == "F") {
        return emitScalarChain(CommandType::Fade);
    }
    if (code == "M") {
        return emitPairChain(CommandType::Move);
    }
    if (code == "MX") {
        return emitScalarChain(CommandType::MoveX);
    }
    if (code == "MY") {
        return emitScalarChain(CommandType::MoveY);
    }
    if (code == "S") {
        return emitScalarChain(CommandType::Scale);
    }
    if (code == "V") {
        return emitPairChain(CommandType::VectorScale);
    }
    if (code == "R") {
        return emitScalarChain(CommandType::Rotate);
    }
    if (code == "C") {
        return emitTripleChain(CommandType::Color);
    }
    if (code == "P") {
        Command cmd;
        cmd.easing = easing;
        cmd.startMs = startMs;
        cmd.endMs = endMs;
        const std::string_view param = trim(fields[4]);
        if (param == "H") {
            cmd.type = CommandType::FlipH;
        } else if (param == "V") {
            cmd.type = CommandType::FlipV;
        } else if (param == "A") {
            cmd.type = CommandType::Additive;
        } else {
            return false;
        }
        cmd.sx = 1.0;
        cmd.ex = 1.0;
        outList.push_back(cmd);
        return true;
    }
    return false;
}

struct LoopState {
    bool active = false;
    double startMs = 0.0;
    int count = 0;
    std::vector<Command> body;
};

void flushLoop(Sprite& sprite, LoopState& loop, std::size_t& totalCommands) {
    if (!loop.active || loop.body.empty() || loop.count <= 0) {
        loop = {};
        return;
    }
    double loopDuration = 0.0;
    for (const Command& c : loop.body) {
        loopDuration = std::max(loopDuration, c.endMs);
    }
    if (loopDuration <= 0.0) {
        loopDuration = 1.0;
    }
    const int iterations = std::min(loop.count, kMaxLoopIterations);
    for (int iter = 0; iter < iterations; ++iter) {
        const double offset = loop.startMs + static_cast<double>(iter) * loopDuration;
        for (Command c : loop.body) {
            if (sprite.commands.size() >= kMaxCommandsPerSprite || totalCommands >= kMaxTotalCommands) {
                loop = {};
                return;
            }
            c.startMs += offset;
            c.endMs += offset;
            sprite.commands.push_back(c);
            ++totalCommands;
        }
    }
    loop = {};
}

enum class Section {
    None,
    General,
    Variables,
    Events,
    Other,
};

void parseInto(std::string_view text, Storyboard& sb, std::size_t& totalCommands) {
    std::string_view rest = stripBom(text);
    Section section = Section::None;
    std::vector<Variable> vars;
    bool varsSorted = false;
    Sprite* activeSprite = nullptr;
    LoopState loop;
    bool skipCompound = false;

    auto closeLoop = [&] {
        if (activeSprite != nullptr) {
            flushLoop(*activeSprite, loop, totalCommands);
        } else {
            loop = {};
        }
        skipCompound = false;
    };

    while (!rest.empty()) {
        const std::size_t nl = rest.find('\n');
        std::string_view raw = nl == std::string_view::npos ? rest : rest.substr(0, nl);
        rest = nl == std::string_view::npos ? std::string_view{} : rest.substr(nl + 1);
        if (!raw.empty() && raw.back() == '\r') {
            raw.remove_suffix(1);
        }

        const std::string_view trimmed = trim(raw);
        if (trimmed.empty() || (trimmed.size() >= 2 && trimmed[0] == '/' && trimmed[1] == '/')) {
            continue;
        }
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            closeLoop();
            activeSprite = nullptr;
            const std::string_view name = trimmed.substr(1, trimmed.size() - 2);
            if (name == "General") {
                section = Section::General;
            } else if (name == "Variables") {
                section = Section::Variables;
            } else if (name == "Events") {
                section = Section::Events;
                if (!varsSorted && !vars.empty()) {
                    std::sort(vars.begin(), vars.end(), [](const Variable& a, const Variable& b) {
                        return a.key.size() > b.key.size();
                    });
                    varsSorted = true;
                }
            } else {
                section = Section::Other;
            }
            continue;
        }

        if (section == Section::General) {
            const std::size_t colon = trimmed.find(':');
            if (colon != std::string_view::npos && trim(trimmed.substr(0, colon)) == "WidescreenStoryboard") {
                int v = 0;
                if (parseInt(trimmed.substr(colon + 1), v) && v != 0) {
                    sb.widescreen = true;
                }
            }
            continue;
        }

        if (section == Section::Variables) {
            const std::size_t eq = trimmed.find('=');
            if (eq != std::string_view::npos && eq > 0) {
                vars.push_back(
                    {std::string(trim(trimmed.substr(0, eq))), std::string(trimmed.substr(eq + 1))});
                varsSorted = false;
            }
            continue;
        }

        if (section != Section::Events) {
            continue;
        }

        // Measure leading indentation (space, underscore, or tab).
        std::size_t depth = 0;
        while (depth < raw.size() && (raw[depth] == ' ' || raw[depth] == '_' || raw[depth] == '\t')) {
            ++depth;
        }

        std::string expanded(raw.substr(depth));
        applyVariables(expanded, vars);
        const auto fields = splitCsv(expanded);
        if (fields.empty()) {
            continue;
        }

        if (depth == 0) {
            closeLoop();
            activeSprite = nullptr;
            const std::string_view type = trim(fields[0]);
            if (type == "0" && fields.size() >= 3 && sb.backgroundFile.empty()) {
                const std::string bg = unquoteAndNormalizePath(fields[2]);
                if (!bg.empty()) {
                    sb.backgroundFile = bg;
                }
            } else if ((type == "Sprite" || type == "4") && fields.size() >= 6 &&
                       sb.sprites.size() < kMaxSprites) {
                Sprite s;
                s.layer = parseLayer(fields[1]);
                s.origin = parseOrigin(fields[2]);
                s.filePath = unquoteAndNormalizePath(fields[3]);
                (void)parseDouble(fields[4], s.baseX);
                (void)parseDouble(fields[5], s.baseY);
                if (!s.filePath.empty()) {
                    sb.sprites.push_back(std::move(s));
                    activeSprite = &sb.sprites.back();
                }
            } else if ((type == "Animation" || type == "6") && fields.size() >= 8 &&
                       sb.sprites.size() < kMaxSprites) {
                Sprite s;
                s.layer = parseLayer(fields[1]);
                s.origin = parseOrigin(fields[2]);
                s.filePath = unquoteAndNormalizePath(fields[3]);
                (void)parseDouble(fields[4], s.baseX);
                (void)parseDouble(fields[5], s.baseY);
                s.isAnimation = true;
                (void)parseInt(fields[6], s.frameCount);
                (void)parseDouble(fields[7], s.frameDelayMs);
                s.frameCount = std::max(1, s.frameCount);
                s.frameDelayMs = std::max(1.0, s.frameDelayMs);
                if (fields.size() >= 9 && lowerAscii(trim(fields[8])) == "looponce") {
                    s.loopType = LoopType::LoopOnce;
                }
                if (!s.filePath.empty()) {
                    sb.sprites.push_back(std::move(s));
                    activeSprite = &sb.sprites.back();
                }
            }
            continue;
        }

        if (activeSprite == nullptr) {
            continue;
        }

        if (depth == 1 || (!loop.active && !skipCompound)) {
            closeLoop();
            const std::string_view code = trim(fields[0]);
            if (code == "L" && fields.size() >= 3) {
                double loopStart = 0.0;
                int loopCount = 0;
                if (parseDouble(fields[1], loopStart) && parseInt(fields[2], loopCount) && loopCount > 0) {
                    loop.active = true;
                    loop.startMs = loopStart;
                    loop.count = loopCount;
                }
                continue;
            }
            if (code == "T") {
                skipCompound = true; // Gameplay hit-trigger group: skipped in music player mode.
                continue;
            }
            std::vector<Command> parsedCmds;
            if (parseCommands(fields, parsedCmds)) {
                for (const Command& cmd : parsedCmds) {
                    if (activeSprite->commands.size() >= kMaxCommandsPerSprite ||
                        totalCommands >= kMaxTotalCommands) {
                        break;
                    }
                    activeSprite->commands.push_back(cmd);
                    ++totalCommands;
                }
            }
        } else if (depth >= 2 && loop.active && !skipCompound) {
            std::vector<Command> parsedCmds;
            if (parseCommands(fields, parsedCmds)) {
                for (const Command& cmd : parsedCmds) {
                    loop.body.push_back(cmd);
                }
            }
        }
    }
    closeLoop();
}

Result<std::string> readTextFile(const std::filesystem::path& path) {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec) {
        return makeError(ErrorCode::NotFound, "storyboard file not found");
    }
    if (sz > kMaxStoryboardFileBytes) {
        return makeError(ErrorCode::Unsupported, "storyboard file exceeds size limit");
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return makeError(ErrorCode::IoError, "failed to open storyboard file");
    }
    std::string content(static_cast<std::size_t>(sz), '\0');
    if (sz > 0 && !in.read(content.data(), static_cast<std::streamsize>(sz))) {
        return makeError(ErrorCode::IoError, "failed to read storyboard file");
    }
    return content;
}

} // namespace

Storyboard parseStoryboardText(std::string_view osuText, std::string_view osbText) {
    Storyboard sb;
    std::size_t totalCommands = 0;
    if (!osuText.empty()) {
        parseInto(osuText, sb, totalCommands);
    }
    if (!osbText.empty()) {
        parseInto(osbText, sb, totalCommands);
    }

    // Finalize each sprite: sort commands chronologically, record active time bounds, and check if
    // any sprite explicitly references the beatmap's static background image (osu! wiki General Rules).
    const std::string bgLower = lowerAscii(sb.backgroundFile);
    for (Sprite& s : sb.sprites) {
        if (!bgLower.empty() && lowerAscii(s.filePath) == bgLower) {
            sb.hidesBackground = true;
        }
        std::stable_sort(s.commands.begin(), s.commands.end(),
                         [](const Command& a, const Command& b) { return a.startMs < b.startMs; });
        for (const Command& c : s.commands) {
            s.minTimeMs = std::min(s.minTimeMs, c.startMs);
            s.maxTimeMs = std::max(s.maxTimeMs, c.endMs);
        }
    }
    // Remove sprites that have no visual commands (invisible in osu! storyboards).
    std::erase_if(sb.sprites, [](const Sprite& s) { return s.commands.empty(); });
    return sb;
}

Result<Storyboard> loadStoryboardFile(const std::filesystem::path& path) {
    if (path.empty()) {
        return makeError(ErrorCode::InvalidArgument, "storyboard path is empty");
    }
    const std::string ext = lowerAscii(path.extension().string());
    std::string osuText;
    std::string osbText;

    if (ext == ".osb") {
        auto text = readTextFile(path);
        if (!text) {
            return tl::unexpected(text.error());
        }
        osbText = std::move(*text);

        // Also look for a companion .osu in the same folder so WidescreenStoryboard, backgroundFile,
        // and any .osu-level [Events] sprites are preserved even when opened directly via .osb.
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(path.parent_path(), ec)) {
            if (!entry.is_regular_file(ec)) {
                continue;
            }
            if (lowerAscii(entry.path().extension().string()) == ".osu") {
                if (auto osu = readTextFile(entry.path())) {
                    osuText = std::move(*osu);
                }
                break;
            }
        }
    } else {
        if (ext == ".osu") {
            auto text = readTextFile(path);
            if (!text) {
                return tl::unexpected(text.error());
            }
            osuText = std::move(*text);
        } else {
            // Non-.osu companion chart (e.g. .mc in a mixed osu!/Malody folder): locate the .osu
            // file so WidescreenStoryboard and inline [Events] are still read accurately.
            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator(path.parent_path(), ec)) {
                if (!entry.is_regular_file(ec)) {
                    continue;
                }
                if (lowerAscii(entry.path().extension().string()) == ".osu") {
                    if (auto osu = readTextFile(entry.path())) {
                        osuText = std::move(*osu);
                    }
                    break;
                }
            }
        }

        // Also look for a companion .osb in the same beatmap folder (standard osu! layout).
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(path.parent_path(), ec)) {
            if (!entry.is_regular_file(ec)) {
                continue;
            }
            if (lowerAscii(entry.path().extension().string()) == ".osb") {
                if (auto osb = readTextFile(entry.path())) {
                    osbText = std::move(*osb);
                }
                break;
            }
        }
        if (osuText.empty() && osbText.empty()) {
            return makeError(ErrorCode::NotFound, "storyboard file not found");
        }
    }

    return parseStoryboardText(osuText, osbText);
}

} // namespace opus::storyboard
