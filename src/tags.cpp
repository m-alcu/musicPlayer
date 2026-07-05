#include "tags.h"

#include <SDL3/SDL.h>  // must precede stb_image.h (provides Uint8/Uint16)

#include <cmath>
#include <cstdio>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#include "stb_image.h"

namespace tags {
namespace {

// ---------------------------------------------------------------- utilities

uint32_t be32(const uint8_t* p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8  | (uint32_t)p[3];
}
uint32_t be24(const uint8_t* p) {
    return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | (uint32_t)p[2];
}
uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 |
           (uint32_t)p[1] << 8  | (uint32_t)p[0];
}
// ID3 "syncsafe" integers keep the top bit of every byte clear.
uint32_t syncsafe32(const uint8_t* p) {
    return (uint32_t)(p[0] & 0x7f) << 21 | (uint32_t)(p[1] & 0x7f) << 14 |
           (uint32_t)(p[2] & 0x7f) << 7  | (uint32_t)(p[3] & 0x7f);
}

void appendUtf8(std::string& s, uint32_t cp) {
    if (cp < 0x80) {
        s += (char)cp;
    } else if (cp < 0x800) {
        s += (char)(0xC0 | (cp >> 6));
        s += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        s += (char)(0xE0 | (cp >> 12));
        s += (char)(0x80 | ((cp >> 6) & 0x3F));
        s += (char)(0x80 | (cp & 0x3F));
    } else {
        s += (char)(0xF0 | (cp >> 18));
        s += (char)(0x80 | ((cp >> 12) & 0x3F));
        s += (char)(0x80 | ((cp >> 6) & 0x3F));
        s += (char)(0x80 | (cp & 0x3F));
    }
}

std::string latin1ToUtf8(const uint8_t* p, size_t n) {
    std::string s;
    for (size_t i = 0; i < n && p[i]; ++i) appendUtf8(s, p[i]);
    return s;
}

std::string utf16ToUtf8(const uint8_t* p, size_t n, bool bigEndian) {
    std::string s;
    for (size_t i = 0; i + 1 < n; i += 2) {
        uint32_t u = bigEndian ? (uint32_t)(p[i] << 8 | p[i + 1])
                               : (uint32_t)(p[i + 1] << 8 | p[i]);
        if (!u) break;
        if (u >= 0xD800 && u <= 0xDBFF && i + 3 < n) {  // surrogate pair
            uint32_t lo = bigEndian ? (uint32_t)(p[i + 2] << 8 | p[i + 3])
                                    : (uint32_t)(p[i + 3] << 8 | p[i + 2]);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                i += 2;
            }
        }
        appendUtf8(s, u);
    }
    return s;
}

// Decode an ID3 text payload: first byte selects the encoding.
// 0 = ISO-8859-1, 1 = UTF-16 with BOM, 2 = UTF-16BE, 3 = UTF-8.
std::string id3Text(const uint8_t* p, size_t n) {
    if (n < 2) return "";
    uint8_t enc = p[0];
    ++p; --n;
    switch (enc) {
        case 0: return latin1ToUtf8(p, n);
        case 1:
            if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE)
                return utf16ToUtf8(p + 2, n - 2, false);
            if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF)
                return utf16ToUtf8(p + 2, n - 2, true);
            return utf16ToUtf8(p, n, false);
        case 2: return utf16ToUtf8(p, n, true);
        default: {
            std::string s((const char*)p, n);
            if (size_t z = s.find('\0'); z != std::string::npos) s.resize(z);
            return s;
        }
    }
}

std::string trimmed(std::string s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    size_t b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

int leadingInt(const std::string& s) {
    int v = 0; bool any = false;
    for (char c : s) {
        if (c < '0' || c > '9') break;
        v = v * 10 + (c - '0');
        any = true;
        if (v > 100000) break;
    }
    return any ? v : 0;
}

std::vector<uint8_t> readFilePrefix(FILE* f, size_t n) {
    std::vector<uint8_t> buf(n);
    size_t got = std::fread(buf.data(), 1, n, f);
    buf.resize(got);
    return buf;
}

// ------------------------------------------------------------------- ID3v2

// Reads the whole ID3v2 tag block into memory (tags with art are typically a
// few hundred KB) and walks its frames. `wantArt` selects whether text fields
// or the picture payload are extracted.
bool parseId3v2(FILE* f, Meta* meta, std::vector<uint8_t>* artOut) {
    uint8_t hdr[10];
    std::rewind(f);
    if (std::fread(hdr, 1, 10, f) != 10) return false;
    if (std::memcmp(hdr, "ID3", 3) != 0) return false;
    int ver = hdr[3];                       // 2 / 3 / 4
    uint8_t tagFlags = hdr[5];
    uint32_t tagSize = syncsafe32(hdr + 6); // excludes this 10-byte header
    if (ver < 2 || ver > 4 || tagSize == 0 || tagSize > 64u * 1024 * 1024)
        return false;

    std::vector<uint8_t> tag = readFilePrefix(f, tagSize);

    // Whole-tag unsynchronisation (v2.2/2.3): undo FF 00 -> FF.
    if (tagFlags & 0x80) {
        size_t w = 0;
        for (size_t i = 0; i < tag.size(); ++i) {
            tag[w++] = tag[i];
            if (tag[i] == 0xFF && i + 1 < tag.size() && tag[i + 1] == 0x00) ++i;
        }
        tag.resize(w);
    }

    size_t pos = 0;
    if (ver >= 3 && (tagFlags & 0x40) && tag.size() >= 4) {  // extended header
        uint32_t ext = ver == 4 ? syncsafe32(tag.data()) : be32(tag.data());
        pos = (ver == 4 ? ext : ext + 4);
        if (pos >= tag.size()) return false;
    }

    const size_t idLen = ver == 2 ? 3 : 4;
    const size_t hdrLen = ver == 2 ? 6 : 10;
    bool gotAny = false;

    while (pos + hdrLen <= tag.size()) {
        const uint8_t* fh = tag.data() + pos;
        if (fh[0] == 0) break;  // padding reached
        char id[5] = {0};
        std::memcpy(id, fh, idLen);
        uint32_t fsize = ver == 2 ? be24(fh + 3)
                       : ver == 3 ? be32(fh + 4)
                                  : syncsafe32(fh + 4);
        uint16_t fflags = ver == 2 ? 0 : (uint16_t)(fh[8] << 8 | fh[9]);
        pos += hdrLen;
        if (fsize == 0 || pos + fsize > tag.size()) break;
        const uint8_t* body = tag.data() + pos;
        size_t blen = fsize;
        pos += fsize;

        // Skip frames using compression/encryption; undo per-frame unsync.
        if (ver >= 3 && (fflags & (ver == 3 ? 0x00C0 : 0x000C))) continue;
        std::vector<uint8_t> unsynced;
        if (ver == 4 && (fflags & 0x0002)) {
            unsynced.reserve(blen);
            for (size_t i = 0; i < blen; ++i) {
                unsynced.push_back(body[i]);
                if (body[i] == 0xFF && i + 1 < blen && body[i + 1] == 0) ++i;
            }
            body = unsynced.data();
            blen = unsynced.size();
        }

        auto is = [&](const char* v2, const char* v34) {
            return std::strcmp(id, ver == 2 ? v2 : v34) == 0;
        };

        if (meta) {
            if (is("TT2", "TIT2")) { meta->title  = trimmed(id3Text(body, blen)); gotAny = true; }
            else if (is("TP1", "TPE1")) { meta->artist = trimmed(id3Text(body, blen)); gotAny = true; }
            else if (is("TAL", "TALB")) { meta->album  = trimmed(id3Text(body, blen)); gotAny = true; }
            else if (is("TRK", "TRCK")) { meta->track  = leadingInt(id3Text(body, blen)); gotAny = true; }
            else if (is("TYE", "TYER") || is("---", "TDRC") || is("---", "TDRL")) {
                int y = leadingInt(id3Text(body, blen));
                if (y && !meta->year) meta->year = y;
                gotAny = true;
            } else if (is("PIC", "APIC")) {
                meta->hasArt = true;
            }
        }

        if (artOut && is("PIC", "APIC") && blen > 4) {
            // [enc][mime\0 | 3-char format][pictype][description\0*][data]
            uint8_t enc = body[0];
            size_t p = 1;
            if (ver == 2) {
                p += 3;  // "PNG"/"JPG"
            } else {
                while (p < blen && body[p]) ++p;
                ++p;
            }
            if (p < blen) ++p;  // picture type byte
            if (enc == 1 || enc == 2) {  // UTF-16 description: 00 00 terminator
                while (p + 1 < blen && (body[p] || body[p + 1])) p += 2;
                p += 2;
            } else {
                while (p < blen && body[p]) ++p;
                ++p;
            }
            if (p < blen) {
                artOut->assign(body + p, body + blen);
                return true;
            }
        }
    }
    return artOut ? false : gotAny;
}

// ------------------------------------------------------------------- ID3v1

bool parseId3v1(FILE* f, Meta& meta) {
    if (std::fseek(f, -128, SEEK_END) != 0) return false;
    uint8_t t[128];
    if (std::fread(t, 1, 128, f) != 128 || std::memcmp(t, "TAG", 3) != 0)
        return false;
    auto field = [&](int off, int len) {
        size_t n = 0;
        while (n < (size_t)len && t[off + n]) ++n;
        return trimmed(latin1ToUtf8(t + off, n));
    };
    if (meta.title.empty())  meta.title  = field(3, 30);
    if (meta.artist.empty()) meta.artist = field(33, 30);
    if (meta.album.empty())  meta.album  = field(63, 30);
    if (!meta.year)          meta.year   = leadingInt(field(93, 4));
    if (!meta.track && t[125] == 0 && t[126]) meta.track = t[126];  // v1.1
    return true;
}

// ---------------------------------------------------------------- WAV INFO

bool parseWavInfo(FILE* f, Meta& meta) {
    uint8_t hdr[12];
    std::rewind(f);
    if (std::fread(hdr, 1, 12, f) != 12) return false;
    if (std::memcmp(hdr, "RIFF", 4) != 0 || std::memcmp(hdr + 8, "WAVE", 4) != 0)
        return false;

    bool got = false;
    for (;;) {
        uint8_t ch[8];
        if (std::fread(ch, 1, 8, f) != 8) break;
        uint32_t sz = le32(ch + 4);
        // A file can hold several LIST INFO chunks (e.g. an encoder stamp
        // before `data` and the real tags after it) — scan them all.
        if (std::memcmp(ch, "LIST", 4) == 0 && sz >= 4) {
            uint8_t kind[4];
            if (std::fread(kind, 1, 4, f) != 4) break;
            if (std::memcmp(kind, "INFO", 4) == 0) {
                std::vector<uint8_t> info = readFilePrefix(f, sz - 4);
                size_t p = 0;
                while (p + 8 <= info.size()) {
                    uint32_t n = le32(info.data() + p + 4);
                    const uint8_t* d = info.data() + p + 8;
                    if (p + 8 + n > info.size()) break;
                    std::string v = trimmed(latin1ToUtf8(d, n));
                    if (!std::memcmp(info.data() + p, "INAM", 4)) { meta.title  = v; got = true; }
                    if (!std::memcmp(info.data() + p, "IART", 4)) { meta.artist = v; got = true; }
                    if (!std::memcmp(info.data() + p, "IPRD", 4)) { meta.album  = v; got = true; }
                    if (!std::memcmp(info.data() + p, "ICRD", 4)) { meta.year = leadingInt(v); got = true; }
                    if (!std::memcmp(info.data() + p, "ITRK", 4)) { meta.track = leadingInt(v); got = true; }
                    p += 8 + n + (n & 1);  // chunks are word-aligned
                }
                if ((sz & 1) && std::fseek(f, 1, SEEK_CUR) != 0) break;
                continue;
            }
            sz -= 4;
        }
        if (std::fseek(f, (long)(sz + (sz & 1)), SEEK_CUR) != 0) break;
    }
    return got;
}

// --------------------------------------------------------------- MP4 / M4A
// iTunes-style metadata lives at moov.udta.meta.ilst. Each ilst entry (©nam,
// ©ART, ©alb, ©day, trkn, covr, ...) wraps a 'data' box:
//   [size:4]['data'][type:4][locale:4][payload]
// where type 1 = UTF-8 text, 13/14 = JPEG/PNG art, 0 = binary (trkn).

// Return the payload of the first child box named `type`, or nullptr.
const uint8_t* mp4FindBox(const uint8_t* p, const uint8_t* end,
                          const char* type, size_t* len) {
    while (p + 8 <= end) {
        uint64_t sz = be32(p);
        if (sz == 1) {  // 64-bit size follows the type
            if (p + 16 > end) return nullptr;
            sz = (uint64_t)be32(p + 8) << 32 | be32(p + 12);
            if (sz < 16 || sz > (uint64_t)(end - p)) return nullptr;
            if (!std::memcmp(p + 4, type, 4)) {
                *len = (size_t)sz - 16;
                return p + 16;
            }
        } else {
            if (sz == 0) sz = end - p;  // box runs to the end
            if (sz < 8 || sz > (uint64_t)(end - p)) return nullptr;
            if (!std::memcmp(p + 4, type, 4)) {
                *len = (size_t)sz - 8;
                return p + 8;
            }
        }
        p += sz;
    }
    return nullptr;
}

bool parseMp4(FILE* f, Meta* meta, std::vector<uint8_t>* artOut) {
    // Walk the top-level boxes to find moov (usually before or after mdat)
    // and read it whole; tags plus art comfortably fit in memory.
    std::vector<uint8_t> moov;
    std::rewind(f);
    for (;;) {
        uint8_t hdr[16];
        if (std::fread(hdr, 1, 8, f) != 8) return false;
        uint64_t sz = be32(hdr);
        size_t hdrLen = 8;
        if (sz == 1) {
            if (std::fread(hdr + 8, 1, 8, f) != 8) return false;
            sz = (uint64_t)be32(hdr + 8) << 32 | be32(hdr + 12);
            hdrLen = 16;
        }
        if (sz < hdrLen) return false;
        if (!std::memcmp(hdr + 4, "moov", 4)) {
            uint64_t body = sz - hdrLen;
            if (body > 64u * 1024 * 1024) return false;
            moov = readFilePrefix(f, (size_t)body);
            break;
        }
        if (std::fseek(f, (long)(sz - hdrLen), SEEK_CUR) != 0) return false;
    }

    // The ilst can hang off moov.udta (iTunes, ffmpeg) or a trak's udta
    // (gstreamer's mp4mux) — take whichever holds entries.
    auto findIlst = [](const uint8_t* p, const uint8_t* end,
                       size_t* n) -> const uint8_t* {
        if (!(p = mp4FindBox(p, end, "udta", n))) return nullptr;
        end = p + *n;
        if (!(p = mp4FindBox(p, end, "meta", n))) return nullptr;
        end = p + *n;
        if (*n < 4) return nullptr;
        p += 4;  // 'meta' is a full box: version + flags precede its children
        p = mp4FindBox(p, end, "ilst", n);
        return (p && *n >= 8) ? p : nullptr;
    };

    const uint8_t* mv = moov.data();
    const uint8_t* mvEnd = mv + moov.size();
    size_t n = 0;
    const uint8_t* p = findIlst(mv, mvEnd, &n);
    if (!p) {
        const uint8_t* t = mv;
        size_t tn = 0;
        while (!p && (t = mp4FindBox(t, mvEnd, "trak", &tn))) {
            p = findIlst(t, t + tn, &n);
            t += tn;  // next search starts after this trak
        }
    }
    if (!p) return false;
    const uint8_t* end = p + n;

    bool got = false;
    while (p + 8 <= end) {
        uint32_t sz = be32(p);
        if (sz < 8 || sz > (uint32_t)(end - p)) break;
        char id[5] = {0};
        std::memcpy(id, p + 4, 4);
        size_t dn = 0;
        const uint8_t* d = mp4FindBox(p + 8, p + sz, "data", &dn);
        p += sz;
        if (!d || dn < 8) continue;
        uint32_t dtype = be32(d);
        const uint8_t* payload = d + 8;
        size_t plen = dn - 8;

        auto text = [&] {
            return dtype == 1 ? trimmed(std::string((const char*)payload, plen))
                              : std::string();
        };
        if (meta) {
            if (!std::strcmp(id, "\xA9" "nam")) { meta->title  = text(); got = true; }
            else if (!std::strcmp(id, "\xA9" "ART")) { meta->artist = text(); got = true; }
            else if (!std::strcmp(id, "\xA9" "alb")) { meta->album  = text(); got = true; }
            else if (!std::strcmp(id, "\xA9" "day")) { meta->year = leadingInt(text()); got = true; }
            else if (!std::strcmp(id, "trkn") && plen >= 4) {
                meta->track = (int)(payload[2] << 8 | payload[3]);
                got = true;
            } else if (!std::strcmp(id, "covr")) {
                meta->hasArt = true;
                got = true;
            }
        }
        if (artOut && !std::strcmp(id, "covr") && plen > 0) {
            artOut->assign(payload, payload + plen);
            return true;
        }
    }
    return artOut ? false : got;
}

bool hasSuffix(const std::string& s, const char* suf) {
    size_t n = std::strlen(suf);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i) {
        char a = s[s.size() - n + i], b = suf[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (a != b) return false;
    }
    return true;
}

}  // namespace

bool read(const std::string& path, Meta& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out = Meta{};
    if (hasSuffix(path, ".wav")) {
        parseWavInfo(f, out);
    } else if (hasSuffix(path, ".m4a")) {
        parseMp4(f, &out, nullptr);
    } else {
        parseId3v2(f, &out, nullptr);
        if (out.title.empty() || out.artist.empty() || out.album.empty() ||
            !out.year)
            parseId3v1(f, out);
    }
    std::fclose(f);
    return true;
}

namespace {
std::vector<uint8_t> decodeRGBA(const std::vector<uint8_t>& raw, int& w,
                                int& h) {
    if (raw.empty()) return {};
    int comp = 0;
    stbi_uc* px = stbi_load_from_memory(raw.data(), (int)raw.size(),
                                        &w, &h, &comp, 4);
    if (!px) { w = h = 0; return {}; }
    std::vector<uint8_t> rgba(px, px + (size_t)w * h * 4);
    stbi_image_free(px);
    return rgba;
}
}  // namespace

std::vector<uint8_t> readArtRGBA(const std::string& path, int& w, int& h) {
    w = h = 0;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return {};
    std::vector<uint8_t> raw;
    if (hasSuffix(path, ".m4a")) parseMp4(f, nullptr, &raw);
    else                         parseId3v2(f, nullptr, &raw);
    std::fclose(f);
    return decodeRGBA(raw, w, h);
}

std::vector<uint8_t> loadImageRGBA(const std::string& path, int& w, int& h) {
    w = h = 0;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return {};
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::rewind(f);
    std::vector<uint8_t> raw;
    if (n > 0 && n < 64 * 1024 * 1024) raw = readFilePrefix(f, (size_t)n);
    std::fclose(f);
    return decodeRGBA(raw, w, h);
}

}  // namespace tags
