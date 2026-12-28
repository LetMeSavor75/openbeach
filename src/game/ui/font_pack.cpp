#include "font_pack.h"
#include "core/ascii_case.h"
#include "core/code_pages.h"
#include "core/pack_path.h"
#include "core/png_read.h"
#include "formats/data_patch.h"
#include <nlohmann/json.hpp>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>

namespace obl::font_pack {
bool ReadFont(const std::filesystem::path& pack, std::string_view name, Font& font, std::string& error)
{
    std::string id(name);
    for (char& c : id) {
        c = ascii::Lower(c);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            error = "invalid font name";
            return false;
        }
    }
    auto file = pack_path::Resolve(pack, "fonts/" + id + ".json");
    try {
        auto read = [&](const std::filesystem::path& path) {
            data_patch::Input in(path);
            if (!in) throw std::runtime_error("cannot open (Import the game data again)");
            return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
        };
        auto doc = nlohmann::json::parse(read(file));
        if (doc.at("format") != "obl.font" || doc.at("version") != 1 || doc.at("name") != id || doc.at("atlas") != id + ".png")
            throw std::runtime_error("invalid font metadata");
        Font result;
        result.size = doc.at("size").get<uint32_t>();
        result.bold = doc.at("bold").get<bool>();
        if (!result.size) throw std::runtime_error("invalid font size");
        auto parseCode = [](const std::string& key) {
            if (key.size() < 4 || key.size() > 6) throw std::runtime_error("invalid code point key");
            uint32_t code = 0;
            for (char c : key) {
                if (c >= '0' && c <= '9') code = (code << 4) | static_cast<uint32_t>(c - '0');
                else if (c >= 'a' && c <= 'f') code = (code << 4) | static_cast<uint32_t>(c - 'a' + 10);
                else throw std::runtime_error("invalid code point key");
            }
            return code;
        };
        std::map<uint32_t, ui::GlyphRect> byCode;
        for (const auto& [key, rect] : doc.at("glyphs").items()) {
            if (!rect.is_array() || rect.size() != 4) throw std::runtime_error("invalid glyph rectangle");
            auto component = [&](int i) {
                int v = rect.at(i).get<int>();
                if (v < 0 || v > 65535) throw std::runtime_error("invalid glyph coordinate");
                return static_cast<uint16_t>(v);
            };
            const uint32_t code = parseCode(key);
            byCode[code] = {component(0), component(1), component(2), component(3)};
        }
        const bool polish = id.find("pol") != std::string::npos;
        std::array<std::string, 256> codes;
        std::map<uint32_t, unsigned> byteOf;
        for (unsigned b = 0; b < 256; ++b) {
            const unsigned cp = code_pages::CodePoint(polish, b);
            if (cp == code_pages::kUndefinedCodePoint) continue;
            char key[8];
            std::snprintf(key, sizeof(key), "%04x", cp);
            codes[b] = key;
            byteOf.emplace(cp, b);
        }
        // A font with glyphs outside the language's code page is a wide (CJK) font: all its glyphs go into the sorted Unicode
        // table and the byte table keeps the glyphs whose code points are in the code page.
        bool wide = false;
        for (const auto& [code, rect] : byCode)
            if (!byteOf.contains(code)) wide = true;
        if (wide) {
            result.wideGlyphs.reserve(byCode.size());
            for (const auto& [code, rect] : byCode) result.wideGlyphs.push_back({code, rect});
            const auto question = byCode.find('?');
            for (unsigned b = 0; b < 256; ++b) {
                const unsigned cp = code_pages::CodePoint(polish, b);
                if (cp == code_pages::kUndefinedCodePoint) continue;
                const auto found = byCode.find(cp);
                if (found != byCode.end()) result.glyphs[b] = found->second;
                else if (question != byCode.end()) result.glyphs[b] = question->second;
            }
        } else {
            for (unsigned b = 0; b < 256; ++b) {
                const unsigned cp = code_pages::CodePoint(polish, b);
                if (cp == code_pages::kUndefinedCodePoint) continue;
                const auto found = byCode.find(cp);
                if (found == byCode.end()) throw std::runtime_error("glyph missing from the font");
                result.glyphs[b] = found->second;
            }
            // Undefined code-page bytes cannot be emitted by converted text; give them the missing glyph.
            const auto question = byCode.find('?');
            if (question == byCode.end()) throw std::runtime_error("glyph missing from the font");
            for (unsigned b = 0; b < 256; ++b)
                if (codes[b].empty()) result.glyphs[b] = question->second;
        }
        if (doc.contains("kerning")) {
            for (const auto& pair : doc.at("kerning")) {
                if (!pair.is_array() || pair.size() != 3) throw std::runtime_error("invalid kerning pair");
                auto byte = [&](const std::string& key) -> int {
                    const auto found = byteOf.find(parseCode(key));
                    return found == byteOf.end() ? -1 : static_cast<int>(found->second);
                };
                const int a = byte(pair[0].get<std::string>()), b = byte(pair[1].get<std::string>());
                if (a < 0 || b < 0) {
                    if (!wide) throw std::runtime_error("kerning glyph missing from the font");
                    continue; // wide glyphs carry no kerning
                }
                const int delta = pair[2].get<int>();
                if (delta < -128 || delta > 127) throw std::runtime_error("invalid kerning delta");
                result.kerning[a * 255 + b] = static_cast<int8_t>(delta);
            }
        }
        file = pack_path::Resolve(pack, "fonts/" + id + ".png");
        png_read::Image image;
        if (!png_read::Decode(read(file), image, error)) throw std::runtime_error(error);
        if (image.channels != 2 || image.bitDepth != 8) throw std::runtime_error("font atlas must be gray+alpha8");
        result.width = image.width;
        result.height = image.height;
        for (size_t i = 0; i < image.bytes.size(); i += 2) {
            uint8_t v = image.bytes[i];
            if (v > 3 || image.bytes[i + 1] != (v ? 255 : 0)) throw std::runtime_error("invalid font pixel bits");
            result.pixels.push_back(v);
        }
        for (const auto& g : result.glyphs)
            if (g.left > g.right || g.top > g.bottom || g.right > result.width || g.bottom > result.height)
                throw std::runtime_error("glyph outside atlas");
        for (const auto& glyph : result.wideGlyphs)
            if (glyph.rect.left > glyph.rect.right || glyph.rect.top > glyph.rect.bottom || glyph.rect.right > result.width ||
                    glyph.rect.bottom > result.height)
                throw std::runtime_error("glyph outside atlas");
        font = std::move(result);
        return true;
    } catch (const std::exception& e) {
        error = file.string() + ": " + e.what();
        return false;
    }
}
} // namespace obl::font_pack
