#pragma once

// Plugin settings, persisted in Data/SKSE/Plugins/NotificationTweaks.ini
// (under MO2 the file lands in overwrite/ on first save). Read once at
// kDataLoaded, written by the menu whenever a value is committed.
namespace NT
{
    enum class Align : int
    {
        kLeft = 0,
        kCenter = 1,
        kRight = 2
    };

    // Share of a block's width between its left edge and the anchor of a_align.
    inline float AnchorShare(Align a_align)
    {
        return a_align == Align::kCenter ? 0.5F : a_align == Align::kRight ? 1.0F : 0.0F;
    }

    // a_left moved so that something a_width wide stays on a screen a_screen
    // wide; wider than the screen, it starts at the left edge.
    inline float KeepOnScreen(float a_left, float a_width, float a_screen = 1.0F)
    {
        return std::clamp(a_left, 0.0F, std::max(0.0F, a_screen - a_width));
    }

    // Left edge of something a_width wide (both as fractions of the screen
    // width) anchored at a_posX, moved fully onto the screen.
    inline float AnchoredLeft(float a_posX, Align a_align, float a_width)
    {
        return KeepOnScreen(a_posX - AnchorShare(a_align) * a_width, a_width);
    }

    // The alignment "Auto" picks for a block by its center: left third left,
    // right third right, else centered.
    inline Align AutoAlignFor(float a_center)
    {
        return a_center < 1.0F / 3.0F ? Align::kLeft : a_center > 2.0F / 3.0F ? Align::kRight : Align::kCenter;
    }

    // Where the lines are anchored (Settings::posX, align, autoAlign).
    struct Anchor
    {
        float posX;
        Align align;
        bool  autoAlign;
    };

    // The menu's alignment choice: Auto (a_auto, picks by the block's center
    // like the layout editor) or fixed a_align. The block (a_blockWidth wide)
    // stays in place, only the anchor moves inside it. Choosing what is
    // already set changes nothing.
    inline Anchor SwitchAlignment(const Anchor& a_from, bool a_auto, Align a_align, float a_blockWidth)
    {
        if (a_auto && a_from.autoAlign) {
            return a_from;
        }
        const float left = AnchoredLeft(a_from.posX, a_from.align, a_blockWidth);
        const Align align = a_auto ? AutoAlignFor(left + a_blockWidth * 0.5F) : a_align;
        if (align == a_from.align) {
            return { a_from.posX, align, a_auto };
        }
        return { std::clamp(left + AnchorShare(align) * a_blockWidth, 0.0F, 1.0F), align, a_auto };
    }

    enum class TextEffect : int
    {
        kNone = 0,
        kShadow = 1,
        kOutline = 2
    };

    template <class T>
    struct Range
    {
        T min;
        T max;
    };

    // Allowed values: LoadSettings clamps the INI to them and the menu and
    // the layout editor use the same bounds.
    namespace Limits
    {
        inline constexpr Range<float> kPos{ 0.0F, 1.0F };
        inline constexpr Range<float> kMaxWidth{ 0.1F, 1.0F };
        inline constexpr Range<int>   kMaxVisible{ 1, 20 };
        inline constexpr Range<float> kFontSize{ 8.0F, 72.0F };
        inline constexpr Range<float> kLineSpacing{ 0.0F, 30.0F };
        inline constexpr Range<float> kBackground{ 0.0F, 1.0F };
        inline constexpr Range<float> kQueueDelay{ 0.1F, 5.0F };
        inline constexpr Range<float> kDuration{ 0.5F, 30.0F };
        inline constexpr Range<float> kFadeIn{ 0.0F, 3.0F };
        inline constexpr Range<float> kFadeOut{ 0.0F, 5.0F };
        inline constexpr Range<float> kMergeWindow{ 0.05F, 2.0F };
        inline constexpr Range<int>   kYpsLimit{ 30, 1000 };
        // Center notifications: offset in HUD units (the HUD movie is 1280 x 720
        // units at any resolution) and scale factor.
        inline constexpr Range<float> kCenterX{ -640.0F, 640.0F };
        inline constexpr Range<float> kCenterY{ -400.0F, 720.0F };
        inline constexpr Range<float> kCenterScale{ 0.3F, 3.0F };
    }

    // The big notifications in the middle of the screen, in the groups that
    // can each get their own place.
    enum class CenterGroup : int
    {
        kLocation,
        kQuest,
        kSkill,
        kShout,
        kCount
    };
    inline constexpr std::size_t kCenterGroups = static_cast<std::size_t>(CenterGroup::kCount);

    // Per CenterGroup: INI key prefix in [CenterNotifications], also used in logs.
    inline constexpr std::array<const char*, kCenterGroups> kCenterKeys = { "Location", "Quest", "Skill", "Shout" };

    // Where a group shows, relative to the Vanilla spot and size.
    struct CenterPlacement
    {
        float x = 0.0F;  // HUD units, + right
        float y = 0.0F;  // HUD units, + down
        float scale = 1.0F;

        bool operator==(const CenterPlacement&) const = default;
    };

    // Font size and line spacing are stored as pixels at this screen height.
    inline constexpr float kReferenceHeight = 1080.0F;

    struct Settings
    {
        // [General]
        bool enabled = true;  // false: Vanilla HUD shows the notifications again
        bool verboseLog = false;  // INI only: log every notification and merge (debug level)

        // [Layout] PosX/PosY are fractions of the screen and mark the anchor
        // of the block: its top edge, and depending on Align its left edge,
        // horizontal center or right edge.
        // Defaults match the Vanilla lines (measured against the Vanilla HUD
        // on SE 1.5.97 at 1280x720): same corner, size and newest line on top.
        float posX = 0.014F;
        float posY = 0.023F;
        Align align = Align::kLeft;
        bool  autoAlign = true;  // true: the layout editor sets align from where the block is placed (thirds of the screen)
        bool  newestOnTop = true;
        float maxWidth = 0.45F;  // fraction of the screen width; longer lines wrap
        int   maxVisible = 6;
        bool  showInMenus = false;  // false: lines wait while a full-screen menu (inventory, map) is open
        bool  showOverJournal = false;  // with showInMenus: false keeps the journal (and pause menu) clear, like Vanilla

        // [Style]
        std::string font;  // ImGui font name from the SKSE Menu Framework atlas; empty = default
        // Pixels at 1080p; the overlay scales both with the screen height so
        // the defaults look the same at every resolution.
        float       fontSize = 42.0F;
        float       lineSpacing = 3.0F;
        float       textColor[4] = { 1.0F, 1.0F, 1.0F, 1.0F };
        TextEffect  effect = TextEffect::kShadow;
        float       backgroundAlpha = 0.0F;

        // [Timing]
        bool  immediate = true;      // false: one line per QueueDelay, like the Vanilla queue
        float queueDelay = 1.0F;     // seconds between lines when not immediate
        float duration = 3.0F;       // seconds fully visible (Vanilla shows a line about 3 s)
        float fadeIn = 0.15F;
        float fadeOut = 0.75F;
        bool  stackDuplicates = true;  // identical visible text -> "(x2)" instead of a new line

        // [Compatibility]
        bool  mergeYps = true;      // YPS Immersive Fashion: thoughts split in two halves
        bool  mergeBos = true;      // Bimbos of Skyrim: continuation in the same <font> color
        bool  mergeGeneric = false; // any two lines: no sentence end + lowercase continuation
        float mergeWindow = 0.35F;  // seconds the second half may arrive after the first
        int   ypsLimit = 80;        // YPS LongThoughtLimit (MCM); only longer thoughts are split
        bool  drawIconFonts = true; // draw icon-font glyphs (Oblivion Interaction Icons) from the library fontconfig.txt maps the face to

        // [CenterNotifications]
        std::array<CenterPlacement, kCenterGroups> center{};
    };

    // The values the game thread reads while capturing. The menu and the
    // overlay own Settings on the render thread; LoadSettings/SaveSettings
    // publish this copy under a lock, so the game thread never reads
    // Settings itself.
    struct CaptureSettings
    {
        bool  enabled = true;
        bool  stackDuplicates = true;
        bool  mergeYps = true;
        bool  mergeBos = true;
        bool  mergeGeneric = false;
        float mergeWindow = 0.35F;
        float duration = 4.0F;  // general display time; with fadeIn it bounds the stacking window unless a line has its own time
        float fadeIn = 0.15F;
        int   ypsLimit = 80;
        bool  drawIconFonts = true;
        bool  verboseLog = false;
        std::array<CenterPlacement, kCenterGroups> center{};
    };

    // Render thread (menu, overlay) and startup: the full settings.
    Settings& Config();
    void      LoadSettings();
    void      SaveSettings();

    // Menu reset: display style and timing back to defaults; the switch,
    // logging and the compatibility rules stay. Saves.
    void ResetDisplaySettings();

    // Menu: Auto (a_auto) or a fixed alignment, see SwitchAlignment.
    // a_blockWidth: the lines' width as a fraction of the screen width. Saves.
    void SetAlignment(bool a_auto, Align a_align, float a_blockWidth);

    // Any thread: a copy of the capture values as last loaded or saved.
    CaptureSettings CaptureConfig();

    // Any thread, lock-free: CaptureConfig().enabled, for the per-frame hooks.
    bool CaptureEnabled();

    // [Hidden]: the hide keys (Markup::LineHideKey) of lines the player hid in
    // the HUD. Capture owns the live set and calls these.
    std::vector<std::string> ReadHiddenKeys();
    void                     WriteHiddenKeys(const std::vector<std::string>& a_keys);

    // [Durations]: own display time per hide key, set on the History page;
    // same format as [Hidden] plus TimeN (seconds).
    std::map<std::string, float> ReadDurations();
    void                         WriteDurations(const std::map<std::string, float>& a_durations);
}
