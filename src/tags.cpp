// tags.cpp  --  read a song's title and artist from the file (no game code here).
//
// MP3: ID3v2.2/2.3/2.4 (TIT2/TPE1, TT2/TP1), then ID3v1. FLAC / OGG Vorbis / Opus: Vorbis comments
// (TITLE=, ARTIST=). WAV: LIST/INFO (INAM, IART). Anything missing comes from the file name:
// "Artist - Title.mp3" gives both, otherwise the name is the title.

#include "tags.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace fm {
namespace {

std::string utf16_to_utf8(const wchar_t* w, int n)
{
    if (n <= 0) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0, nullptr, nullptr);
    std::string s(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, n, s.data(), len, nullptr, nullptr);
    return s;
}

std::string latin1_to_utf8(const uint8_t* p, size_t n)
{
    std::wstring w;
    for (size_t i = 0; i < n && p[i]; ++i) w.push_back((wchar_t)p[i]);
    return utf16_to_utf8(w.data(), (int)w.size());
}

std::string trim(std::string s)
{
    while (!s.empty() && (unsigned char)s.back() <= ' ') s.pop_back();
    size_t i = 0;
    while (i < s.size() && (unsigned char)s[i] <= ' ') ++i;
    return s.substr(i);
}

// ID3v2 text frame body: encoding byte + text.
std::string id3_text(const uint8_t* p, size_t n)
{
    if (n < 1) return {};
    const uint8_t enc = p[0];
    ++p; --n;
    if (enc == 0) return latin1_to_utf8(p, n);
    if (enc == 3) {
        size_t k = 0;
        while (k < n && p[k]) ++k;
        return std::string(reinterpret_cast<const char*>(p), k);
    }
    // UTF-16 with BOM (1) or big-endian without (2).
    bool be = enc == 2;
    if (enc == 1 && n >= 2) {
        if (p[0] == 0xFE && p[1] == 0xFF) be = true;
        if ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF)) { p += 2; n -= 2; }
    }
    std::wstring w;
    for (size_t i = 0; i + 1 < n; i += 2) {
        const wchar_t c = be ? (wchar_t)((p[i] << 8) | p[i + 1]) : (wchar_t)(p[i] | (p[i + 1] << 8));
        if (!c) break;
        w.push_back(c);
    }
    return utf16_to_utf8(w.data(), (int)w.size());
}

uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint32_t le32(const uint8_t* p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
uint32_t syncsafe(const uint8_t* p) { return (uint32_t)(p[0] & 0x7F) << 21 | (p[1] & 0x7F) << 14 | (p[2] & 0x7F) << 7 | (p[3] & 0x7F); }

void parse_id3v2(const std::vector<uint8_t>& b, std::string& title, std::string& artist)
{
    if (b.size() < 10 || memcmp(b.data(), "ID3", 3) != 0) return;
    const int ver = b[3];
    const size_t end = std::min<size_t>(b.size(), 10 + syncsafe(&b[6]));
    size_t pos = 10;
    if ((b[5] & 0x40) && ver >= 3 && pos + 4 <= end)   // extended header
        pos += ver == 4 ? syncsafe(&b[pos]) : be32(&b[pos]) + 4;
    while (pos < end) {
        if (ver == 2) {
            if (pos + 6 > end || !b[pos]) break;
            const size_t sz = (size_t)b[pos + 3] << 16 | b[pos + 4] << 8 | b[pos + 5];
            const uint8_t* id = &b[pos];
            pos += 6;
            if (pos + sz > end) break;
            if (!memcmp(id, "TT2", 3) && title.empty()) title = id3_text(&b[pos], sz);
            if (!memcmp(id, "TP1", 3) && artist.empty()) artist = id3_text(&b[pos], sz);
            pos += sz;
        } else {
            if (pos + 10 > end || !b[pos]) break;
            const size_t sz = ver == 4 ? syncsafe(&b[pos + 4]) : be32(&b[pos + 4]);
            const uint8_t* id = &b[pos];
            pos += 10;
            if (pos + sz > end) break;
            if (!memcmp(id, "TIT2", 4) && title.empty()) title = id3_text(&b[pos], sz);
            if (!memcmp(id, "TPE1", 4) && artist.empty()) artist = id3_text(&b[pos], sz);
            pos += sz;
        }
    }
}

// Vorbis comment block: vendor length + vendor, count, then length-prefixed "KEY=value".
void parse_vorbis_comments(const uint8_t* p, size_t n, std::string& title, std::string& artist)
{
    if (n < 8) return;
    size_t pos = 4 + (size_t)le32(p);
    if (pos + 4 > n) return;
    const uint32_t count = le32(p + pos);
    pos += 4;
    for (uint32_t i = 0; i < count && pos + 4 <= n; ++i) {
        const size_t len = le32(p + pos);
        pos += 4;
        if (pos + len > n) break;
        const std::string kv(reinterpret_cast<const char*>(p + pos), len);
        pos += len;
        const size_t eq = kv.find('=');
        if (eq == std::string::npos) continue;
        std::string key = kv.substr(0, eq);
        for (auto& c : key) c = (char)toupper((unsigned char)c);
        if (key == "TITLE" && title.empty()) title = kv.substr(eq + 1);
        if (key == "ARTIST" && artist.empty()) artist = kv.substr(eq + 1);
    }
}

void parse_flac(const std::vector<uint8_t>& b, std::string& title, std::string& artist)
{
    if (b.size() < 8 || memcmp(b.data(), "fLaC", 4) != 0) return;
    size_t pos = 4;
    while (pos + 4 <= b.size()) {
        const bool last = b[pos] & 0x80;
        const int type = b[pos] & 0x7F;
        const size_t len = (size_t)b[pos + 1] << 16 | b[pos + 2] << 8 | b[pos + 3];
        pos += 4;
        if (type == 4) {
            parse_vorbis_comments(&b[pos], std::min(len, b.size() - pos), title, artist);
            return;
        }
        pos += len;
        if (last) break;
    }
}

size_t find(const std::vector<uint8_t>& b, const char* pat, size_t n)
{
    for (size_t i = 0; i + n <= b.size(); ++i)
        if (!memcmp(&b[i], pat, n)) return i;
    return std::string::npos;
}

void parse_ogg(const std::vector<uint8_t>& b, std::string& title, std::string& artist)
{
    if (b.size() < 4 || memcmp(b.data(), "OggS", 4) != 0) return;
    // The comment packet sits in the first pages; page headers inside it are rare for short tags.
    size_t at = find(b, "\x03vorbis", 7);
    if (at != std::string::npos) at += 7;
    else if ((at = find(b, "OpusTags", 8)) != std::string::npos) at += 8;
    else return;
    parse_vorbis_comments(&b[at], b.size() - at, title, artist);
}

void parse_wav(const std::vector<uint8_t>& b, std::string& title, std::string& artist)
{
    if (b.size() < 12 || memcmp(b.data(), "RIFF", 4) != 0) return;
    auto chunk = [&](const char* id) -> std::string {
        const size_t at = find(b, id, 4);
        if (at == std::string::npos || at + 8 > b.size()) return {};
        const size_t len = std::min<size_t>(le32(&b[at + 4]), b.size() - at - 8);
        return latin1_to_utf8(&b[at + 8], len);
    };
    if (title.empty()) title = chunk("INAM");
    if (artist.empty()) artist = chunk("IART");
}

} // namespace

void read_tags(const std::wstring& path, std::string& title, std::string& artist)
{
    title.clear();
    artist.clear();
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (f) {
        std::vector<uint8_t> b(512 * 1024);
        b.resize(fread(b.data(), 1, b.size(), f));
        parse_id3v2(b, title, artist);
        parse_flac(b, title, artist);
        parse_ogg(b, title, artist);
        parse_wav(b, title, artist);
        if ((title.empty() || artist.empty()) && b.size() >= 3 && memcmp(b.data(), "OggS", 4) != 0 &&
            _fseeki64(f, -128, SEEK_END) == 0) {
            uint8_t v1[128];
            if (fread(v1, 1, 128, f) == 128 && !memcmp(v1, "TAG", 3)) {
                if (title.empty()) title = latin1_to_utf8(v1 + 3, 30);
                if (artist.empty()) artist = latin1_to_utf8(v1 + 33, 30);
            }
        }
        fclose(f);
    }
    title = trim(title);
    artist = trim(artist);

    // File name fallback: "Artist - Title.ext".
    if (title.empty() || artist.empty()) {
        std::wstring name = path.substr(path.find_last_of(L"\\/") + 1);
        if (const size_t dot = name.find_last_of(L'.'); dot != std::wstring::npos) name.resize(dot);
        const std::string n = utf16_to_utf8(name.data(), (int)name.size());
        const size_t sep = n.find(" - ");
        if (sep != std::string::npos) {
            if (artist.empty()) artist = trim(n.substr(0, sep));
            if (title.empty()) title = trim(n.substr(sep + 3));
        } else if (title.empty()) {
            title = trim(n);
        }
    }
    // '~' starts a formatting token in game text.
    for (auto* s : {&title, &artist})
        for (auto& c : *s)
            if (c == '~') c = '-';
}

} // namespace fm
