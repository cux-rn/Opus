// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/lyrics/JapaneseRomaji.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#endif

namespace opus::lyrics {

namespace {

bool decodeUtf8(std::string_view text, std::size_t& pos, char32_t& cp) noexcept {
    if (pos >= text.size()) {
        return false;
    }
    const auto b0 = static_cast<unsigned char>(text[pos]);
    if (b0 < 0x80) {
        cp = b0;
        ++pos;
        return true;
    }
    if ((b0 & 0xE0) == 0xC0 && pos + 1 < text.size()) {
        cp = ((b0 & 0x1Fu) << 6) | (static_cast<unsigned char>(text[pos + 1]) & 0x3Fu);
        pos += 2;
        return true;
    }
    if ((b0 & 0xF0) == 0xE0 && pos + 2 < text.size()) {
        cp = ((b0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(text[pos + 1]) & 0x3Fu) << 6) |
             (static_cast<unsigned char>(text[pos + 2]) & 0x3Fu);
        pos += 3;
        return true;
    }
    if ((b0 & 0xF8) == 0xF0 && pos + 3 < text.size()) {
        cp = ((b0 & 0x07u) << 18) | ((static_cast<unsigned char>(text[pos + 1]) & 0x3Fu) << 12) |
             ((static_cast<unsigned char>(text[pos + 2]) & 0x3Fu) << 6) |
             (static_cast<unsigned char>(text[pos + 3]) & 0x3Fu);
        pos += 4;
        return true;
    }
    cp = b0;
    ++pos;
    return true;
}

void appendUtf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

char32_t toHiragana(char32_t cp) noexcept {
    if (cp >= 0x3041 && cp <= 0x3096) {
        return cp;
    }
    if (cp >= 0x30A1 && cp <= 0x30F6) {
        return cp - 0x60;
    }
    return 0;
}

bool isKanaCp(char32_t cp) noexcept {
    return (cp >= 0x3041 && cp <= 0x309F) || (cp >= 0x30A1 && cp <= 0x30FF) || (cp >= 0x31F0 && cp <= 0x31FF);
}

bool isJapaneseScriptCp(char32_t cp) noexcept {
    return isKanaCp(cp) || (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF) ||
           cp == 0x3005; // 々
}

bool hasJapaneseScript(std::wstring_view w) noexcept {
    for (const wchar_t ch : w) {
        if (isJapaneseScriptCp(static_cast<char32_t>(ch))) {
            return true;
        }
    }
    return false;
}

std::vector<RubySegment> buildFallbackRubySegments(std::string_view utf8) {
    std::vector<RubySegment> out;
    std::size_t pos = 0;
    std::string cur;
    bool curKana = false;
    bool started = false;
    auto flush = [&]() {
        if (cur.empty()) {
            return;
        }
        if (curKana) {
            out.push_back({cur, kanaToRomaji(cur)});
        } else {
            out.push_back({cur, {}});
        }
        cur.clear();
    };
    while (pos < utf8.size()) {
        const std::size_t start = pos;
        char32_t cp = 0;
        if (!decodeUtf8(utf8, pos, cp)) {
            break;
        }
        const bool isK = isKanaCp(cp) || cp == 0x30FC;
        if (started && isK != curKana) {
            flush();
        }
        curKana = isK;
        started = true;
        cur.append(utf8.substr(start, pos - start));
    }
    flush();
    return out;
}

std::string_view kanaDigraph(char32_t a, char32_t b) noexcept {
    switch (a) {
    case 0x304D: // き
        if (b == 0x3083) {
            return "kya";
        }
        if (b == 0x3085) {
            return "kyu";
        }
        if (b == 0x3087) {
            return "kyo";
        }
        break;
    case 0x304E: // ぎ
        if (b == 0x3083) {
            return "gya";
        }
        if (b == 0x3085) {
            return "gyu";
        }
        if (b == 0x3087) {
            return "gyo";
        }
        break;
    case 0x3057: // し
        if (b == 0x3083) {
            return "sha";
        }
        if (b == 0x3085) {
            return "shu";
        }
        if (b == 0x3087) {
            return "sho";
        }
        if (b == 0x3047) {
            return "she";
        }
        break;
    case 0x3058: // じ
        if (b == 0x3083) {
            return "ja";
        }
        if (b == 0x3085) {
            return "ju";
        }
        if (b == 0x3087) {
            return "jo";
        }
        if (b == 0x3047) {
            return "je";
        }
        break;
    case 0x3061: // ち
        if (b == 0x3083) {
            return "cha";
        }
        if (b == 0x3085) {
            return "chu";
        }
        if (b == 0x3087) {
            return "cho";
        }
        if (b == 0x3047) {
            return "che";
        }
        break;
    case 0x3062: // ぢ
        if (b == 0x3083) {
            return "ja";
        }
        if (b == 0x3085) {
            return "ju";
        }
        if (b == 0x3087) {
            return "jo";
        }
        break;
    case 0x306B: // に
        if (b == 0x3083) {
            return "nya";
        }
        if (b == 0x3085) {
            return "nyu";
        }
        if (b == 0x3087) {
            return "nyo";
        }
        break;
    case 0x3072: // ひ
        if (b == 0x3083) {
            return "hya";
        }
        if (b == 0x3085) {
            return "hyu";
        }
        if (b == 0x3087) {
            return "hyo";
        }
        break;
    case 0x3073: // び
        if (b == 0x3083) {
            return "bya";
        }
        if (b == 0x3085) {
            return "byu";
        }
        if (b == 0x3087) {
            return "byo";
        }
        break;
    case 0x3074: // ぴ
        if (b == 0x3083) {
            return "pya";
        }
        if (b == 0x3085) {
            return "pyu";
        }
        if (b == 0x3087) {
            return "pyo";
        }
        break;
    case 0x307F: // み
        if (b == 0x3083) {
            return "mya";
        }
        if (b == 0x3085) {
            return "myu";
        }
        if (b == 0x3087) {
            return "myo";
        }
        break;
    case 0x308A: // り
        if (b == 0x3083) {
            return "rya";
        }
        if (b == 0x3085) {
            return "ryu";
        }
        if (b == 0x3087) {
            return "ryo";
        }
        break;
    case 0x3075: // ふ
        if (b == 0x3041) {
            return "fa";
        }
        if (b == 0x3043) {
            return "fi";
        }
        if (b == 0x3047) {
            return "fe";
        }
        if (b == 0x3049) {
            return "fo";
        }
        break;
    case 0x3046: // う
        if (b == 0x3043) {
            return "wi";
        }
        if (b == 0x3047) {
            return "we";
        }
        if (b == 0x3049) {
            return "wo";
        }
        break;
    case 0x3094: // ゔ
        if (b == 0x3041) {
            return "va";
        }
        if (b == 0x3043) {
            return "vi";
        }
        if (b == 0x3047) {
            return "ve";
        }
        if (b == 0x3049) {
            return "vo";
        }
        break;
    case 0x3066: // て
        if (b == 0x3043) {
            return "ti";
        }
        if (b == 0x3085) {
            return "tyu";
        }
        break;
    case 0x3067: // で
        if (b == 0x3043) {
            return "di";
        }
        if (b == 0x3085) {
            return "dyu";
        }
        break;
    case 0x3068: // と
        if (b == 0x3045) {
            return "tu";
        }
        break;
    case 0x3069: // ど
        if (b == 0x3045) {
            return "du";
        }
        break;
    default:
        break;
    }
    return {};
}

std::string_view kanaMonograph(char32_t h) noexcept {
    switch (h) {
    case 0x3041:
    case 0x3042:
        return "a";
    case 0x3043:
    case 0x3044:
        return "i";
    case 0x3045:
    case 0x3046:
        return "u";
    case 0x3047:
    case 0x3048:
        return "e";
    case 0x3049:
    case 0x304A:
        return "o";
    case 0x304B:
    case 0x3095:
        return "ka";
    case 0x304C:
        return "ga";
    case 0x304D:
        return "ki";
    case 0x304E:
        return "gi";
    case 0x304F:
        return "ku";
    case 0x3050:
        return "gu";
    case 0x3051:
    case 0x3096:
        return "ke";
    case 0x3052:
        return "ge";
    case 0x3053:
        return "ko";
    case 0x3054:
        return "go";
    case 0x3055:
        return "sa";
    case 0x3056:
        return "za";
    case 0x3057:
        return "shi";
    case 0x3058:
        return "ji";
    case 0x3059:
        return "su";
    case 0x305A:
        return "zu";
    case 0x305B:
        return "se";
    case 0x305C:
        return "ze";
    case 0x305D:
        return "so";
    case 0x305E:
        return "zo";
    case 0x305F:
        return "ta";
    case 0x3060:
        return "da";
    case 0x3061:
        return "chi";
    case 0x3062:
        return "ji";
    case 0x3064:
        return "tsu";
    case 0x3065:
        return "zu";
    case 0x3066:
        return "te";
    case 0x3067:
        return "de";
    case 0x3068:
        return "to";
    case 0x3069:
        return "do";
    case 0x306A:
        return "na";
    case 0x306B:
        return "ni";
    case 0x306C:
        return "nu";
    case 0x306D:
        return "ne";
    case 0x306E:
        return "no";
    case 0x306F:
        return "ha";
    case 0x3070:
        return "ba";
    case 0x3071:
        return "pa";
    case 0x3072:
        return "hi";
    case 0x3073:
        return "bi";
    case 0x3074:
        return "pi";
    case 0x3075:
        return "fu";
    case 0x3076:
        return "bu";
    case 0x3077:
        return "pu";
    case 0x3078:
        return "he";
    case 0x3079:
        return "be";
    case 0x307A:
        return "pe";
    case 0x307B:
        return "ho";
    case 0x307C:
        return "bo";
    case 0x307D:
        return "po";
    case 0x307E:
        return "ma";
    case 0x307F:
        return "mi";
    case 0x3080:
        return "mu";
    case 0x3081:
        return "me";
    case 0x3082:
        return "mo";
    case 0x3083:
    case 0x3084:
        return "ya";
    case 0x3085:
    case 0x3086:
        return "yu";
    case 0x3087:
    case 0x3088:
        return "yo";
    case 0x3089:
        return "ra";
    case 0x308A:
        return "ri";
    case 0x308B:
        return "ru";
    case 0x308C:
        return "re";
    case 0x308D:
        return "ro";
    case 0x308E:
    case 0x308F:
        return "wa";
    case 0x3090:
        return "i";
    case 0x3091:
        return "e";
    case 0x3092:
        return "o";
    case 0x3093:
        return "n";
    case 0x3094:
        return "vu";
    default:
        return {};
    }
}

bool isVowel(char c) noexcept {
    return c == 'a' || c == 'i' || c == 'u' || c == 'e' || c == 'o';
}

std::string normalizeSpaces(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    bool prevSpace = true;
    for (const char c : input) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!prevSpace) {
                out.push_back(' ');
                prevSpace = true;
            }
        } else {
            out.push_back(c);
            prevSpace = false;
        }
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

#ifdef _WIN32

// Minimal standard COM definition for Windows MSIME IFELanguage (stable since Windows 98).
#pragma pack(push, 1)
struct OpusWdd {
    WORD wDispPos;
    WORD wReadPos;
    WORD cchDisp;
    WORD cchRead;
    DWORD reserve1;
    WORD nPos;
    WORD bits;
    void* pReserved;
};

struct OpusMorrslt {
    DWORD dwSize;
    WCHAR* pwchOutput;
    WORD cchOutput;
    WCHAR* pwchRead;
    WORD cchRead;
    WORD* pchInputPos;
    WORD* pchOutputIdxWDD;
    WORD* pchReadIdxWDD;
    WORD* paMonoRubyPos;
    OpusWdd* pWDD;
    INT cWDD;
    void* pPrivate;
};
#pragma pack(pop)

struct OpusIFELanguage : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Open() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetJMorphResult(DWORD dwRequest, DWORD dwCMode, INT cwchInput,
                                                      const WCHAR* pwchInput, DWORD* pfCInfo,
                                                      OpusMorrslt** ppResult) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConversionModeCaps(DWORD* pdwCaps) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPhonetic(BSTR string, LONG start, LONG length, BSTR* phonetic) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConversion(BSTR string, LONG start, LONG length, BSTR* result) = 0;
};

constexpr DWORD kFelangReqRev = 0x00030000u;
constexpr DWORD kFelangCmodeHiraganaOut = 0x00000000u;
constexpr GUID kIidIFELanguage = {
    0x019F7152u, 0xE6DBu, 0x11D0u, {0x83u, 0xC3u, 0x00u, 0xC0u, 0x4Fu, 0xDDu, 0xB8u, 0x2Eu}};

std::wstring utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) {
        return {};
    }
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), n);
    return w;
}

std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) {
        return {};
    }
    const int n =
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

bool isSuffixGlueKana(std::wstring_view seg) noexcept {
    if (seg.size() == 1) {
        const wchar_t c = seg[0];
        return c == L'い' || c == L'る' || c == L'う' || c == L'た' || c == L'て' || c == L'ん' ||
               c == L'っ' || c == L'く' || c == L'す' || c == L'む' || c == L'ぶ' || c == L'ぬ' ||
               c == L'り' || c == L'だ' || c == L'え';
    }
    return seg == L"りて" || seg == L"って" || seg == L"ない" || seg == L"ます" || seg == L"ませ" ||
           seg == L"ましょう" || seg == L"れた" || seg == L"めた" || seg == L"いて" || seg == L"して" ||
           seg == L"てる" || seg == L"なきゃ" || seg == L"ましょ";
}

bool isCreditHeaderLine(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    static constexpr std::string_view kPrefixes[] = {
        "作词", "作詞", "作曲", "编曲", "編曲", "混音", "母带", "制作人", "演唱", "歌手",
    };
    for (const std::string_view p : kPrefixes) {
        if (text.starts_with(p)) {
            return true;
        }
    }
    return false;
}

class MsImeSession {
public:
    MsImeSession() {
        const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        m_uninitCom = (hrInit == S_OK || hrInit == S_FALSE);
        CLSID clsid{};
        if (FAILED(CLSIDFromProgID(L"MSIME.Japan", &clsid))) {
            return;
        }
        void* raw = nullptr;
        if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, kIidIFELanguage, &raw)) ||
            raw == nullptr) {
            return;
        }
        m_lang = static_cast<OpusIFELanguage*>(raw);
        if (FAILED(m_lang->Open())) {
            m_lang->Release();
            m_lang = nullptr;
        }
    }

    ~MsImeSession() {
        if (m_lang != nullptr) {
            m_lang->Close();
            m_lang->Release();
        }
        if (m_uninitCom) {
            CoUninitialize();
        }
    }

    MsImeSession(const MsImeSession&) = delete;
    MsImeSession& operator=(const MsImeSession&) = delete;

    [[nodiscard]] bool available() const noexcept { return m_lang != nullptr; }

    struct MorphResult {
        std::string flatRomaji;
        std::vector<RubySegment> segments;
    };

    [[nodiscard]] MorphResult analyze(std::string_view utf8Line) const {
        MorphResult result;
        if (m_lang == nullptr) {
            return result;
        }
        const std::wstring wInput = utf8ToWide(utf8Line);
        if (wInput.empty()) {
            return result;
        }
        const std::wstring_view wInputView(wInput);
        OpusMorrslt* res = nullptr;
        const HRESULT hr =
            m_lang->GetJMorphResult(kFelangReqRev, kFelangCmodeHiraganaOut, static_cast<INT>(wInput.size()),
                                    wInput.c_str(), nullptr, &res);
        if (FAILED(hr) || res == nullptr) {
            return result;
        }

        std::string assembled;
        if (res->pwchOutput != nullptr && res->cchOutput > 0) {
            const std::wstring_view fullOut(res->pwchOutput, res->cchOutput);
            if (res->pWDD != nullptr && res->cWDD > 0) {
                std::size_t lastSrcEnd = 0;
                for (int i = 0; i < res->cWDD; ++i) {
                    const OpusWdd& w = res->pWDD[i];
                    if (w.wDispPos >= fullOut.size() || w.cchDisp == 0) {
                        continue;
                    }
                    const std::size_t len = std::min<std::size_t>(
                        w.cchDisp, fullOut.size() - static_cast<std::size_t>(w.wDispPos));
                    const std::wstring_view readSeg = fullOut.substr(w.wDispPos, len);

                    std::wstring_view srcSeg;
                    if (w.wReadPos < wInputView.size() && w.cchRead > 0) {
                        const std::size_t sLen = std::min<std::size_t>(
                            w.cchRead, wInputView.size() - static_cast<std::size_t>(w.wReadPos));
                        if (w.wReadPos > lastSrcEnd) {
                            const std::wstring_view gap =
                                wInputView.substr(lastSrcEnd, w.wReadPos - lastSrcEnd);
                            result.segments.push_back({wideToUtf8(gap), {}});
                        }
                        srcSeg = wInputView.substr(w.wReadPos, sLen);
                        lastSrcEnd = std::max(lastSrcEnd, static_cast<std::size_t>(w.wReadPos) + sLen);
                    }

                    if (readSeg == L" " || readSeg == L"\u3000" || srcSeg == L" " || srcSeg == L"\u3000") {
                        if (!assembled.empty() && assembled.back() != ' ') {
                            assembled.push_back(' ');
                        }
                        if (!srcSeg.empty()) {
                            result.segments.push_back({wideToUtf8(srcSeg), {}});
                        }
                        continue;
                    }

                    std::string roma;
                    // Common standalone grammatical particles: は -> wa, へ -> e, を -> o.
                    if (readSeg == L"は") {
                        roma = "wa";
                    } else if (readSeg == L"へ") {
                        roma = "e";
                    } else if (readSeg == L"を") {
                        roma = "o";
                    } else {
                        roma = kanaToRomaji(wideToUtf8(readSeg));
                    }

                    const bool glue = isSuffixGlueKana(readSeg);
                    if (!roma.empty()) {
                        if (!assembled.empty() && assembled.back() != ' ' && !glue) {
                            assembled.push_back(' ');
                        }
                        assembled.append(roma);
                    }

                    if (!srcSeg.empty()) {
                        const std::string srcUtf8 = wideToUtf8(srcSeg);
                        const std::string rubyRoma = hasJapaneseScript(srcSeg) ? roma : std::string{};
                        if (glue && !result.segments.empty() && !result.segments.back().romaji.empty() &&
                            !rubyRoma.empty()) {
                            result.segments.back().text.append(srcUtf8);
                            result.segments.back().romaji.append(rubyRoma);
                        } else {
                            result.segments.push_back({srcUtf8, rubyRoma});
                        }
                    }
                }
                if (lastSrcEnd < wInputView.size()) {
                    result.segments.push_back({wideToUtf8(wInputView.substr(lastSrcEnd)), {}});
                }
            } else {
                assembled = kanaToRomaji(wideToUtf8(fullOut));
            }
        }
        CoTaskMemFree(res);
        result.flatRomaji = normalizeSpaces(assembled);
        return result;
    }

private:
    OpusIFELanguage* m_lang = nullptr;
    bool m_uninitCom = false;
};

#endif

} // namespace

bool containsJapaneseKana(std::string_view utf8) noexcept {
    std::size_t pos = 0;
    char32_t cp = 0;
    while (decodeUtf8(utf8, pos, cp)) {
        if (isKanaCp(cp)) {
            return true;
        }
    }
    return false;
}

std::string kanaToRomaji(std::string_view utf8) {
    std::vector<char32_t> cps;
    cps.reserve(utf8.size());
    std::size_t pos = 0;
    char32_t cp = 0;
    while (decodeUtf8(utf8, pos, cp)) {
        cps.push_back(cp);
    }

    std::string out;
    out.reserve(utf8.size() * 2);
    bool geminate = false;

    for (std::size_t i = 0; i < cps.size(); ++i) {
        const char32_t c = cps[i];
        if (c == 0x3000) {
            out.push_back(' ');
            geminate = false;
            continue;
        }
        if (c == 0x30FC) { // ー prolonged sound mark
            if (!out.empty() && isVowel(out.back())) {
                out.push_back(out.back());
            }
            geminate = false;
            continue;
        }
        const char32_t h = toHiragana(c);
        if (h == 0) {
            geminate = false;
            appendUtf8(out, c);
            continue;
        }
        if (h == 0x3063) { // っ / ッ
            geminate = true;
            continue;
        }

        std::string_view syl;
        if (i + 1 < cps.size()) {
            const char32_t nextH = toHiragana(cps[i + 1]);
            if (nextH != 0) {
                syl = kanaDigraph(h, nextH);
                if (!syl.empty()) {
                    ++i;
                }
            }
        }
        if (syl.empty()) {
            syl = kanaMonograph(h);
        }
        if (syl.empty()) {
            geminate = false;
            continue;
        }
        if (geminate) {
            out.push_back(syl.front() == 'c' ? 't' : syl.front());
            geminate = false;
        }
        // Insert apostrophe after 'n' before a vowel or 'y' (e.g. しんあい -> shin'ai).
        if (out.ends_with('n') && (isVowel(syl.front()) || syl.front() == 'y')) {
            // Only when the previous char came from ん (approximate check: not 'nn' or vowel-free).
            if (i > 0 && toHiragana(cps[i - 1]) == 0x3093) {
                out.push_back('\'');
            }
        }
        out.append(syl);
    }

    return normalizeSpaces(out);
}

void populateJapaneseRomaji(Lyrics& lyrics) {
    bool anyJapanese = false;
    for (const LyricLine& line : lyrics.lines) {
        if (!line.isInterlude && containsJapaneseKana(line.text)) {
            anyJapanese = true;
            break;
        }
    }
    if (!anyJapanese) {
        return;
    }

#ifdef _WIN32
    MsImeSession ime;
#endif
    for (LyricLine& line : lyrics.lines) {
        if (line.isInterlude || !line.romaji.empty() || isCreditHeaderLine(line.text) ||
            !containsJapaneseKana(line.text)) {
            continue;
        }
#ifdef _WIN32
        if (ime.available()) {
            auto morph = ime.analyze(line.text);
            line.romaji = std::move(morph.flatRomaji);
            line.romajiSegments = std::move(morph.segments);
        }
#endif
        if (line.romaji.empty()) {
            line.romaji = kanaToRomaji(line.text);
        }
        if (line.romajiSegments.empty() && !line.romaji.empty()) {
            line.romajiSegments = buildFallbackRubySegments(line.text);
        }
    }
}

} // namespace opus::lyrics
