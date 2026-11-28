#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Commands.h"
#if JUCE_WINDOWS
#include <d2d1.h>
#include <dwrite_2.h>
#include <wrl/client.h>
#include <charconv>
#include <set>

namespace afm {
namespace {
using Microsoft::WRL::ComPtr;
constexpr int units = 2048;

class OutlineSink final : public IDWriteGeometrySink {
public:
    std::string path;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override {
        if (result == nullptr) return E_POINTER;
        *result = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IDWriteGeometrySink)) return E_NOINTERFACE;
        *result = static_cast<IDWriteGeometrySink*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs; }
    void STDMETHODCALLTYPE SetFillMode(D2D1_FILL_MODE) override {}
    void STDMETHODCALLTYPE SetSegmentFlags(D2D1_PATH_SEGMENT) override {}
    void STDMETHODCALLTYPE BeginFigure(D2D1_POINT_2F start, D2D1_FIGURE_BEGIN) override {
        path += 'M'; point(start);
    }
    void STDMETHODCALLTYPE AddLines(const D2D1_POINT_2F* points, UINT32 count) override {
        for (UINT32 i = 0; i < count; ++i) { path += 'L'; point(points[i]); }
    }
    void STDMETHODCALLTYPE AddBeziers(const D2D1_BEZIER_SEGMENT* segments, UINT32 count) override {
        for (UINT32 i = 0; i < count; ++i) {
            path += 'C';
            point(segments[i].point1); path += ' ';
            point(segments[i].point2); path += ' ';
            point(segments[i].point3);
        }
    }
    void STDMETHODCALLTYPE EndFigure(D2D1_FIGURE_END end) override {
        if (end == D2D1_FIGURE_END_CLOSED) path += 'Z';
    }
    HRESULT STDMETHODCALLTYPE Close() override { return S_OK; }

private:
    ULONG refs = 1;
    void number(float value) {
        char buffer[32];
        const auto n = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed, 2);
        path.append(buffer, n.ptr);
    }
    void point(D2D1_POINT_2F p) { number(p.x); path += ' '; number(-p.y); }
};

class CharacterSource final : public IDWriteTextAnalysisSource {
public:
    explicit CharacterSource(UINT32 cp) {
        if (cp <= 0xffff) text[length++] = wchar_t(cp);
        else {
            text[length++] = wchar_t(0xd800 + ((cp - 0x10000) >> 10));
            text[length++] = wchar_t(0xdc00 + (cp & 0x3ff));
        }
        if (cp >= 0x3040 && cp <= 0x30ff) locale = L"ja-JP";
        if ((cp >= 0x1100 && cp <= 0x11ff) || (cp >= 0xac00 && cp <= 0xd7af)) locale = L"ko-KR";
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IDWriteTextAnalysisSource)) return E_NOINTERFACE;
        *result = static_cast<IDWriteTextAnalysisSource*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs; }
    HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 pos, WCHAR const** out, UINT32* count) override {
        *count = pos < length ? length - pos : 0;
        *out = *count ? text + pos : nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 pos, WCHAR const** out, UINT32* count) override {
        *count = std::min(pos, length);
        *out = *count ? text : nullptr;
        return S_OK;
    }
    DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override {
        return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
    }
    HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32 pos, UINT32* count, WCHAR const** out) override {
        *count = pos < length ? length - pos : 0; *out = locale; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetNumberSubstitution(UINT32 pos, UINT32* count, IDWriteNumberSubstitution** out) override {
        *count = pos < length ? length - pos : 0; *out = nullptr; return S_OK;
    }
    UINT32 length = 0;
private:
    wchar_t text[2]{};
    const wchar_t* locale = L"zh-CN";
    ULONG refs = 1;
};

struct Face {
    ComPtr<IDWriteFontFace> font;
    DWRITE_FONT_METRICS metrics{};
    explicit Face(ComPtr<IDWriteFontFace> f) : font(std::move(f)) { font->GetMetrics(&metrics); }
    double scale() const { return double(units) / metrics.designUnitsPerEm; }
};

class SystemOutlines {
public:
    SystemOutlines() {
        require(SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(factory.GetAddressOf()))), "Cannot initialize DirectWrite");
        require(SUCCEEDED(factory->GetSystemFontCollection(collection.GetAddressOf(), FALSE)),
            "Cannot open the system font collection");
        ComPtr<IDWriteFactory2> factory2;
        if (SUCCEEDED(factory.As(&factory2))) factory2->GetSystemFontFallback(fallback.GetAddressOf());
    }

    var lookup(const String& family, DWRITE_FONT_WEIGHT weight, const std::set<UINT32>& points) {
        auto& entry = cache[{family.toLowerCase(), weight}];
        if (!entry.loaded) {
            static const wchar_t* defaults[]{L"Microsoft YaHei UI", L"Microsoft YaHei", L"SimSun", L"Segoe UI Symbol"};
            if (family.isEmpty()) for (auto name : defaults) addFace(entry, name, weight);
            else addFace(entry, family.toWideCharPointer(), weight);
            entry.loaded = true;
        }
        auto glyphs = object({});
        for (auto cp : points) {
            auto [it, added] = entry.glyphs.try_emplace(cp);
            if (added) {
                for (const auto& face : entry.faces) {
                    it->second = outline(face, cp);
                    if (!it->second.isVoid()) break;
                }
                if (it->second.isVoid() && family.isEmpty() && fallback) {
                    CharacterSource source(cp);
                    ComPtr<IDWriteFont> mapped;
                    UINT32 length;
                    float scale;
                    auto hr = fallback->MapCharacters(&source, 0, source.length, collection.Get(), nullptr, weight,
                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, &length, mapped.GetAddressOf(), &scale);
                    ComPtr<IDWriteFontFace> face;
                    if (SUCCEEDED(hr) && length == source.length && mapped && SUCCEEDED(mapped->CreateFontFace(face.GetAddressOf())))
                        it->second = outline(Face(std::move(face)), cp, scale);
                }
            }
            if (!it->second.isVoid()) glyphs.getDynamicObject()->setProperty(juce::Identifier(String(cp)), it->second);
        }
        const Face* first = entry.faces.empty() ? nullptr : &entry.faces.front();
        return object({{"units", units}, {"ascent", first ? first->metrics.ascent * first->scale() : 1638.0},
            {"descent", first ? -first->metrics.descent * first->scale() : -410.0}, {"glyphs", glyphs}});
    }

private:
    struct Entry {
        bool loaded = false;
        std::vector<Face> faces;
        std::map<UINT32, var> glyphs;
    };
    ComPtr<IDWriteFactory> factory;
    ComPtr<IDWriteFontCollection> collection;
    ComPtr<IDWriteFontFallback> fallback;
    std::map<std::pair<String, DWRITE_FONT_WEIGHT>, Entry> cache;

    void addFace(Entry& entry, const wchar_t* name, DWRITE_FONT_WEIGHT weight) {
        UINT32 index;
        BOOL exists;
        ComPtr<IDWriteFontFamily> family;
        ComPtr<IDWriteFont> font;
        ComPtr<IDWriteFontFace> face;
        if (SUCCEEDED(collection->FindFamilyName(name, &index, &exists)) && exists
            && SUCCEEDED(collection->GetFontFamily(index, family.GetAddressOf()))
            && SUCCEEDED(family->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, font.GetAddressOf()))
            && SUCCEEDED(font->CreateFontFace(face.GetAddressOf())))
            entry.faces.emplace_back(std::move(face));
    }

    static var outline(const Face& face, UINT32 cp, double fallbackScale = 1) {
        UINT16 index = 0;
        DWRITE_GLYPH_METRICS m{};
        if (FAILED(face.font->GetGlyphIndices(&cp, 1, &index)) || !index
            || FAILED(face.font->GetDesignGlyphMetrics(&index, 1, &m, FALSE))) return {};
        OutlineSink sink;
        if (FAILED(face.font->GetGlyphRunOutline(float(units * fallbackScale), &index, nullptr, nullptr,
                                                 1, FALSE, FALSE, &sink))) return {};
        const double scale = face.scale() * fallbackScale;
        const double advance = m.advanceWidth * scale;
        if (sink.path.empty()) return juce::Array<var>{ advance, var(), var(), var(), var(), "" };
        return juce::Array<var>{ advance, m.leftSideBearing * scale,
            (double(m.verticalOriginY) - m.advanceHeight + m.bottomSideBearing) * scale,
            (double(m.advanceWidth) - m.rightSideBearing) * scale,
            (double(m.verticalOriginY) - m.topSideBearing) * scale, String::fromUTF8(sink.path.c_str()) };
    }
};
}

var fontOutlines(const var& p) {
    require(p["text"].isString(), "font.outlines requires text");
    String family;
    if (p.hasProperty("family")) {
        require(p["family"].isString(), "Invalid font family");
        family = p["family"].toString().trim();
        require(family.isNotEmpty() && family.length() <= 128, "Invalid font family");
    }
    auto weight = DWRITE_FONT_WEIGHT_NORMAL;
    if (p.hasProperty("weight")) {
        require(p["weight"].isString(), "Invalid font weight");
        const auto choice = p["weight"].toString();
        require(choice == "regular" || choice == "bold", "Invalid font weight");
        if (choice == "bold") weight = DWRITE_FONT_WEIGHT_BOLD;
    }
    const auto text = p["text"].toString();
    std::set<UINT32> points;
    for (auto cursor = text.getCharPointer(); !cursor.isEmpty();) {
        auto cp = static_cast<UINT32>(cursor.getAndAdvance());
        require(cp <= 0x10ffff && (cp < 0xd800 || cp > 0xdfff), "font.outlines requires Unicode scalars");
        points.insert(cp);
        require(points.size() <= 4096, "font.outlines accepts at most 4096 distinct code points");
    }
    static SystemOutlines outlines;
    return outlines.lookup(family, weight, points);
}
}
#else
namespace afm {
var fontOutlines(const var&) { throw std::runtime_error("System font outlines require DirectWrite"); }
}
#endif
