#include "ui/UiRenderer.h"

#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/input/RectangleArea.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"

#include <Windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <fstream>
#include <mutex>

namespace gamemod_tacz::client::ui {
namespace {
thread_local std::deque<std::string> textKeep;
thread_local unsigned frameDepth = 0;

RectangleArea area(Rect r, float scale, float logical) {
    auto snap = [=](float p) { return std::round(p * logical * scale) / scale; };
    RectangleArea a{};
    a._x0 = snap(r.x);
    a._x1 = snap(r.x + r.w);
    a._y0 = snap(r.y);
    a._y1 = snap(r.y + r.h);
    return a;
}

Point pngDimensions(std::filesystem::path const& path) {
    // Raw PNGs are immutable while active in the renderer's texture cache.
    static std::mutex mutex;
    static std::map<std::filesystem::path, Point> cache;
    std::lock_guard lock(mutex);
    if (auto const found = cache.find(path); found != cache.end()) return found->second;

    std::ifstream file(path, std::ios::binary);
    std::array<unsigned char, 24> header{};
    constexpr std::array<unsigned char, 16> prefix{137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    if (!file.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size())) ||
        !std::equal(prefix.begin(), prefix.end(), header.begin())) return {};
    auto const dimension = [&](std::size_t at) {
        return (static_cast<std::uint32_t>(header[at]) << 24) |
               (static_cast<std::uint32_t>(header[at + 1]) << 16) |
               (static_cast<std::uint32_t>(header[at + 2]) << 8) | header[at + 3];
    };
    auto const w = dimension(16), h = dimension(20);
    if (w == 0 || h == 0 || w > 8192 || h > 8192 || std::uint64_t{w} * h > 16'777'216) return {};
    Point const size{static_cast<float>(w), static_cast<float>(h)};
    if (cache.size() >= 4096) cache.clear();
    cache.emplace(path, size);
    return size;
}

// UTF-8 safe cut, strip Minecraft formatting codes and raw control characters
// in server-controlled labels before measuring or sending them to the font.
std::string safeLabel(std::string_view label) {
    std::string result;
    for (std::size_t i = 0; i < label.size() && i < 384;) {
        auto c = static_cast<unsigned char>(label[i]);
        if (c < 32 || c == 127) {
            ++i;
            continue;
        }
        if (label.substr(i).starts_with("\xC2\xA7")) {
            i = std::min(i + 3, label.size());
            continue;
        }
        auto n = c < 128 ? 1u : c >= 240 ? 4u : c >= 224 ? 3u : c >= 192 ? 2u : 0u;
        if (n == 0) {
            ++i;
            continue;
        }
        if (i + n > label.size()) break;
        result.append(label.substr(i, n));
        i += n;
    }
    return result;
}
} // namespace

void IconPaths::clear() {
    mPaths.clear();
}
void IconPaths::load(std::filesystem::path const& modDir) {
    clear();
    std::error_code ec;
    auto root = std::filesystem::absolute(modDir / "resources" / "client" / "icons", ec);
    if (ec) return;
    for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code status;
        if (!it->is_regular_file(status) || it->path().extension() != ".png") continue;
        auto name = it->path().filename().generic_u8string();
        auto path = it->path().generic_u8string();
        mPaths.emplace(std::string(name.begin(), name.end()), std::string(path.begin(), path.end()));
    }
}
std::string_view IconPaths::raw(std::string_view name) const {
    auto it = mPaths.find(name);
    return it == mPaths.end() ? std::string_view{} : std::string_view{it->second};
}

UiRenderer::UiRenderer(MinecraftUIRenderContext& context, Font& font, IconPaths const& icons, float w, float h,
                       float scale, Point pointer, float logical)
    : width(w / logical), height(h / logical), mouse{pointer.x / logical, pointer.y / logical}, mContext(context),
      mFont(font), mIcons(icons), mScale(std::max(1.0f, scale)), mLogicalScale(logical) {
    ++frameDepth;
}
UiRenderer::~UiRenderer() {
    flushText();
    // Other nested renders on this thread may still reference earlier strings.
    if (--frameDepth == 0) textKeep.clear();
}
void UiRenderer::flushText() {
    mContext.flushText(0.0f, std::nullopt); // LL 26.60.14 adds the optional obfuscation switch time.
}
void UiRenderer::fill(Rect r, Color c) {
    if (!(r.w > 0 && r.h > 0 && c.a > 0)) return;
    mContext.fillRectangle(area(r, mScale, mLogicalScale), mce::Color{c.r, c.g, c.b, 1.0f}, c.a);
}
void UiRenderer::text(Rect r, std::string_view label, Color c, float size, Align align) {
    if (!(r.w > 0 && r.h > 0 && size > 0) || label.empty() || c.a <= 0) return;
    auto s = safeLabel(label);
    if (s.empty()) return;
    // Bedrock's nearest-neighbor bitmap font drops one-pixel strokes below 1:1.
    // Scale the text box with the panel, not its glyphs. Snap larger type to a
    // whole number of physical pixels per glyph pixel instead.
    float effectiveSize = 1.f;
    if (size > 1.05f) {
        float const titleSize = size >= 1.4f ? std::max(1.5f, size) : size;
        float pixels = std::round(titleSize * mScale);
        if (size < 1.4f) pixels = std::min(pixels, std::floor(1.25f * mScale));
        effectiveSize = std::max(1.f, pixels / mScale);
    }
    auto line = area(r, mScale, mLogicalScale);
    auto const widthLimit = line._x1 - line._x0;
    auto const wrapHeight = mFont.getWrapHeight();
    if (wrapHeight > 0.f && wrapHeight * effectiveSize > line._y1 - line._y0) {
        // For unusually tight boxes, keep bitmap strokes on whole physical pixels.
        auto const fitPixels = std::floor((line._y1 - line._y0) * mScale / wrapHeight);
        if (fitPixels < 1.f) return;
        effectiveSize = std::min(effectiveSize, fitPixels / mScale);
    }
    if (mFont.getLineLength(s, effectiveSize, false) > widthLimit) {
        std::string const ellipsis{"…"};
        if (mFont.getLineLength(ellipsis, effectiveSize, false) > widthLimit) return;
        do {
            do {
                auto const ch = static_cast<unsigned char>(s.back());
                s.pop_back();
                if ((ch & 0xC0) != 0x80) break;
            } while (!s.empty());
        } while (!s.empty() && mFont.getLineLength(s + ellipsis, effectiveSize, false) > widthLimit);
        s += ellipsis;
    }
    auto const snap = [this](float v) { return std::round(v * mScale) / mScale; };
    if (align != Align::Left) {
        // Letting the engine center an odd number of leftover pixels can put
        // the glyph origin on a half pixel even when the box edges are snapped.
        auto const extra = std::max(0.f, widthLimit - mFont.getLineLength(s, effectiveSize, false));
        auto const maxOffset = std::floor(extra * mScale) / mScale;
        line._x0 += align == Align::Center ? std::min(maxOffset, snap(extra * .5f)) : maxOffset;
    }
    constexpr auto a = ::ui::TextAlignment::Left;
    auto const lineH = wrapHeight * effectiveSize;
    // Match the native baseline without escaping a compact row's reserved box.
    auto const lineY = std::floor((line._y0 + line._y1 - lineH) * .5f);
    line._y0 = std::clamp(snap(lineY), line._y0, std::max(line._y0, line._y1 - lineH));
    line._y1 = snap(lineY + lineH);
    textKeep.push_back(std::move(s));
    TextMeasureData tm{effectiveSize, 0.0f, false, false, false, a};
    CaretMeasureData cm{0, false};
    mContext.drawText(mFont, line, textKeep.back(), mce::Color{c.r, c.g, c.b, c.a}, 1.0f, a, tm, cm);
}
bool UiRenderer::icon(Rect r, std::string_view name, Color c, std::string_view fallback, bool fitBox) {
    if (!(r.w > 0 && r.h > 0 && c.a > 0)) return false;
    auto const raw = mIcons.raw(name);
    if (!raw.empty()) {
        ResourceLocation const location{Core::PathView{raw}, ResourceFileSystem::Raw};
        auto const handle = mContext.getTexture(location, false);
        auto const& texture = handle.mClientTexture.get();
        if (texture && texture->mIsMissingTexture == IsMissingTexture::No &&
            (static_cast<unsigned char>(texture->mTextureLoadState) &
             static_cast<unsigned char>(TextureLoadState::LoadedBit))) {
            auto const snap = [this](float v) { return std::round(v * mScale) / mScale; };
            auto const fit = snap(std::min(r.w, r.h) * mLogicalScale);
            auto const iside = fitBox ? fit : std::max(16.f / mScale, fit);
            if (iside <= 0.f) return false;
            auto const ix = snap((r.x + r.w * .5f) * mLogicalScale - iside * .5f);
            auto const iy = snap((r.y + r.h * .5f) * mLogicalScale - iside * .5f);
            static HashedString const material{"ui_textured_and_color"};
            mContext.drawImage(texture->mClientTexture.get(), {ix, iy}, {iside, iside}, {0, 0}, {1, 1}, false);
            mContext.flushImages(mce::Color{c.r, c.g, c.b, 1.0f}, c.a, material);
            return true;
        }
    }
    if (fallback.empty())
        fill(r.inset(std::min(r.w, r.h) * .36f), c);
    else
        text(r, fallback, c, .75f, Align::Center);
    return false;
}
bool UiRenderer::imageFile(Rect r, std::filesystem::path const& filePath, Color tint, bool preserveAspect) {
    if (!(r.w > 0 && r.h > 0 && tint.a > 0) || !filePath.is_absolute() || filePath.extension() != ".png") return false;
    auto const size = pngDimensions(filePath);
    if (size.x <= 0 || size.y <= 0) return false;
    auto const u8 = filePath.generic_u8string();
    auto const raw = std::string_view(reinterpret_cast<char const*>(u8.data()), u8.size());
    ResourceLocation const location{Core::PathView{raw}, ResourceFileSystem::Raw};
    auto const handle = mContext.getTexture(location, false);
    auto const& texture = handle.mClientTexture.get();
    if (!texture || texture->mIsMissingTexture != IsMissingTexture::No ||
        !(static_cast<unsigned char>(texture->mTextureLoadState) &
          static_cast<unsigned char>(TextureLoadState::LoadedBit))) return false;

    if (preserveAspect) {
        auto const fit = std::min(r.w / size.x, r.h / size.y);
        auto const w = size.x * fit, h = size.y * fit;
        r = {r.x + (r.w - w) * .5f, r.y + (r.h - h) * .5f, w, h};
    }
    auto const box = area(r, mScale, mLogicalScale);
    if (box._x1 <= box._x0 || box._y1 <= box._y0) return false;
    static HashedString const material{"ui_textured_and_color"};
    mContext.drawImage(texture->mClientTexture.get(), {box._x0, box._y0},
                       {box._x1 - box._x0, box._y1 - box._y0}, {0, 0}, {1, 1}, false);
    mContext.flushImages(mce::Color{tint.r, tint.g, tint.b, 1.f}, tint.a, material);
    return true;
}
void UiRenderer::drawPanel(Rect r, Color accent) {
    fill(r, Line);
    fill(r.inset(1), Panel);
    fill({r.x, r.y, std::min(48.f, r.w), 2}, accent);
}
void UiRenderer::drawCard(Rect r, bool selected) {
    fill(r, selected ? Cyan : Line);
    fill(r.inset(1), Card);
}
void UiRenderer::drawButton(Rect r, std::string_view label, bool enabled, Color tint) {
    bool const hot = enabled && r.contains(mouse);
    fill(r, hot ? tint : Line);
    fill(r.inset(1), hot ? Color{.16f, .24f, .25f} : enabled ? Card : Panel);
    auto const pad = std::min(3.f, r.w * .1f);
    text({r.x + pad, r.y, r.w - 2 * pad, r.h}, label, enabled ? tint : Muted, .88f, Align::Center);
}
void UiRenderer::drawTab(Rect r, std::string_view label, bool selected) {
    drawButton(r, label, true, selected ? Cyan : Muted);
    if (selected) fill({r.x, r.y + r.h - 2, r.w, 2}, Cyan);
}
void UiRenderer::drawProgressBar(Rect r, float progress, Color tint) {
    fill(r, Back);
    fill({r.x, r.y, r.w * std::clamp(progress, 0.f, 1.f), r.h}, tint);
}
void UiRenderer::drawStatCompareBar(Rect r, float base, float current, bool lowerBetter) {
    base = std::clamp(base, 0.f, 1.f);
    current = std::clamp(current, 0.f, 1.f);
    drawProgressBar(r, base, Muted);
    auto good = (current > base) != lowerBetter;
    fill({r.x + r.w * std::min(base, current), r.y, r.w * std::abs(base - current), r.h}, good ? Green : Red);
}
void UiRenderer::drawBadge(Rect r, std::string_view label, Color tint) {
    fill(r, Back);
    fill({r.x, r.y, 1, r.h}, tint);
    text({r.x + 2, r.y, r.w - 4, r.h}, label, tint, .82f, Align::Center);
}
void UiRenderer::drawTextInput(Rect r, std::string_view value, std::string_view placeholder, bool focused,
                               bool caret) {
    fill(r, focused ? Cyan : Line);
    fill(r.inset(1), Back);
    auto label = value.empty() && !focused ? std::string(placeholder) : std::string(value);
    if (focused && caret) label += "|";
    text({r.x + 4, r.y, r.w - 8, r.h}, label, value.empty() && !focused ? Muted : White, .86f);
}
std::string_view pingIcon(int ms) {
    if (ms < 0 || ms >= 250) return "ping_0.png";
    if (ms >= 160) return "ping_1.png";
    if (ms >= 100) return "ping_2.png";
    if (ms >= 60) return "ping_3.png";
    return "ping_4.png";
}
Color pingColor(int ms) {
    return ms < 0 ? Muted : ms < 100 ? Green : ms < 180 ? Amber : Red;
}
Point cursorPoint(float guiScale, float viewWidth, float viewHeight) {
    POINT pt{};
    if (!GetCursorPos(&pt)) return {};
    auto const ownWindow = [](HWND window) {
        DWORD pid = 0;
        if (window) GetWindowThreadProcessId(window, &pid);
        return pid == GetCurrentProcessId();
    };
    HWND hwnd = GetForegroundWindow();
    if (!ownWindow(hwnd)) hwnd = GetActiveWindow();
    if (!ownWindow(hwnd)) hwnd = GetAncestor(WindowFromPoint(pt), GA_ROOT);
    if (!ownWindow(hwnd) || !ScreenToClient(hwnd, &pt)) return {};
    RECT rc{};
    if (GetClientRect(hwnd, &rc) && rc.right > 0 && rc.bottom > 0 && viewWidth > 0 && viewHeight > 0)
        return {static_cast<float>(pt.x) * viewWidth / static_cast<float>(rc.right),
                static_cast<float>(pt.y) * viewHeight / static_cast<float>(rc.bottom)};
    auto const fallback = std::isfinite(guiScale) ? std::max(1.f, guiScale) : 1.f;
    return {static_cast<float>(pt.x) / fallback, static_cast<float>(pt.y) / fallback};
}
} // namespace gamemod_tacz::client::ui
