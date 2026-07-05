#pragma once

// ---------------------------------------------------------------------------
// Metadata reader for .mp3 and .wav files.
//
// MP3: ID3v2.2 / v2.3 / v2.4 text frames (title, artist, album, year, track
// number) with an ID3v1 fallback, and APIC/PIC embedded cover art decoded to
// RGBA with stb_image. WAV: RIFF LIST/INFO sub-chunks (INAM/IART/IPRD/ICRD).
//
// All text is returned as UTF-8 regardless of the encoding stored in the tag.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <string>
#include <vector>

namespace tags {

struct Meta {
    std::string title;    // empty when the file carries no tag
    std::string artist;
    std::string album;
    int         year   = 0;  // 0 = unknown
    int         track  = 0;  // track number within the album, 0 = unknown
    bool        hasArt = false;
};

// Read the text metadata of an .mp3/.wav file (cheap: never decodes audio or
// image data). Missing fields are left empty/0. Returns false only when the
// file can't be opened.
bool read(const std::string& path, Meta& out);

// Extract the embedded cover art (ID3 APIC/PIC frame) and decode it to
// straight RGBA, 4 bytes per pixel. Returns an empty vector when the file has
// no usable picture; on success fills w/h.
std::vector<uint8_t> readArtRGBA(const std::string& path, int& w, int& h);

// Decode an image file (PNG/JPEG/BMP) to RGBA32 — used for folder art like
// cover.jpg. Empty vector on failure.
std::vector<uint8_t> loadImageRGBA(const std::string& path, int& w, int& h);

}  // namespace tags
