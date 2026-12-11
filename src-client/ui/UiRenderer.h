#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>

class Font;
class MinecraftUIRenderContext;

namespace gamemod_tacz::client::ui {
struct Point {
    float x = -1, y = -1;
};
struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    [[nodiscard]] bool contains(Point p) const { return p.x >= x && p.y >= y && p.x < x + w && p.y < y + h; }
    [[nodiscard]] Rect inset(float gap) const { return {x + gap, y + gap, w - 2 * gap, h - 2 * gap}; }
};
struct Color {
    float r, g, b, a = 1.0f;
};
inline constexpr Color Back{.033f, .047f, .055f}, Panel{.067f, .086f, .095f}, Card{.105f, .129f, .141f},
    Line{.26f, .33f, .36f};
inline constexpr Color White{.93f, .96f, .97f}, Muted{.74f, .81f, .86f}, Amber{1.f, .70f, .28f},
    Cyan{.27f, .92f, .92f};
inline constexpr Color Red{1.f, .35f, .36f}, Blue{.34f, .65f, 1.f}, Green{.34f, .92f, .58f};

class IconPaths {
  public:
    void load(std::filesystem::path const& modDir);
    void clear();
    [[nodiscard]] std::string_view raw(std::string_view name) const;

  private:
    std::map<std::string, std::string, std::less<>> mPaths;
};

enum class Align { Left, Center, Right };
class UiRenderer {
  public:
    UiRenderer(MinecraftUIRenderContext&, Font&, IconPaths const&, float width, float height, float guiScale,
               Point mouse = {}, float logicalScale = 1.f);
    ~UiRenderer();
    UiRenderer(UiRenderer const&) = delete;
    UiRenderer& operator=(UiRenderer const&) = delete;
    float const width, height;
    Point const mouse;

    void flushText();
    void fill(Rect r, Color color);
    void text(Rect r, std::string_view label, Color tint = White, float size = 1, Align align = Align::Left);
    bool icon(Rect r, std::string_view name, Color tint = White, std::string_view fallback = {}, bool fitBox = false);
    bool imageFile(Rect r, std::filesystem::path const& filePath, Color tint = {1.f, 1.f, 1.f}, bool preserveAspect = true);
    void drawPanel(Rect r, Color accent = Cyan);
    void drawCard(Rect r, bool selected = false);
    void drawButton(Rect r, std::string_view label, bool enabled = true, Color tint = Cyan);
    void drawTab(Rect r, std::string_view label, bool selected);
    void drawProgressBar(Rect r, float progress, Color tint = Cyan);
    void drawStatCompareBar(Rect r, float base, float current, bool lowerBetter = false);
    void drawBadge(Rect r, std::string_view label, Color tint = Amber);
    void drawTextInput(Rect r, std::string_view value, std::string_view placeholder, bool focused, bool caret);

  private:
    MinecraftUIRenderContext& mContext;
    Font& mFont;
    IconPaths const& mIcons;
    float const mScale, mLogicalScale;
};

[[nodiscard]] std::string_view pingIcon(int ms);
[[nodiscard]] Color pingColor(int ms);
[[nodiscard]] Point cursorPoint(float guiScale, float viewWidth, float viewHeight);
} // namespace gamemod_tacz::client::ui
