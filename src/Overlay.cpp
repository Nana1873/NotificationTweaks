#include "Overlay.h"

#include "Capture.h"
#include "CenterNotifications.h"
#include "IconFont.h"
#include "SKSEMenuFramework.h"
#include "Settings.h"
#include "Text.h"
#include "Translation.h"

namespace
{
    using ImGuiMCP::ImVec2;

    // Layout editor: the lines' frame (minimum width around an empty block,
    // padding), the center boxes' look and the wheel steps.
    constexpr float           kDragMinWidth = 160.0F;
    constexpr float           kDragPadding = 6.0F;
    constexpr ImGuiMCP::ImVec4 kLinesFrameRgb{ 1.0F, 0.85F, 0.3F, 1.0F };
    constexpr ImGuiMCP::ImVec4 kCenterBoxRgb{ 0.45F, 0.8F, 1.0F, 1.0F };
    constexpr ImGuiMCP::ImVec4 kCenterFillRgb{ 0.05F, 0.08F, 0.12F, 1.0F };
    constexpr float           kCenterLabelPad = 4.0F;
    constexpr float           kCenterScaleStep = 0.05F;  // per wheel notch
    constexpr float           kFontSizeStep = 1.0F;      // px at 1080p per wheel notch
    constexpr double          kDeferredSaveDelay = 0.5;  // seconds after the last wheel notch or arrow key
    constexpr float           kArrowStep = 1.0F;         // screen pixels per arrow key press
    constexpr float           kArrowStepShift = 10.0F;   // the same with Shift held

    std::atomic<bool> g_positioning{ false };

    // What the mouse holds in the layout editor, and where it took it.
    enum class Target
    {
        kNone,
        kLines,
        kCenter
    };
    Target                 g_dragTarget = Target::kNone;
    std::size_t            g_dragGroup = 0;  // the center group held with kCenter
    Target                 g_selected = Target::kLines;  // last clicked frame, moved by the arrow keys
    std::size_t            g_selectedGroup = 0;
    ImVec2                 g_grabMouse{ 0.0F, 0.0F };
    ImVec2                 g_grabLines{ 0.0F, 0.0F };  // left edge and top of the lines' block at grab, screen pixels
    NT::CenterPlacement    g_grabPlace;                 // the group's placement at grab
    double                 g_saveAt = 0.0;              // pending save (wheel, arrows), ImGui time; 0 = none
    float                  g_editorWidth = 0.0F;        // the lines' frame as last shown, fraction of the screen width; 0 = not yet

    ImGuiMCP::ImU32 Rgba(const ImGuiMCP::ImVec4& a_rgb, float a_alpha)
    {
        return ImGuiMCP::ColorConvertFloat4ToU32({ a_rgb.x, a_rgb.y, a_rgb.z, a_alpha });
    }

    bool Contains(const std::pair<ImVec2, ImVec2>& a_rect, ImVec2 a_point)
    {
        return a_point.x >= a_rect.first.x && a_point.x <= a_rect.second.x && a_point.y >= a_rect.first.y && a_point.y <= a_rect.second.y;
    }

    const std::string& CenterName(std::size_t a_group)
    {
        const auto& t = NT::Translation::S();
        const std::string* names[NT::kCenterGroups] = { &t.centerLocation, &t.centerQuest, &t.centerSkill, &t.centerShout };
        return *names[a_group];
    }

    struct Piece
    {
        std::string                                text;
        std::optional<NT::IconFont::GlyphImage>    icon;  // drawn instead of text
        std::uint32_t                              rgb = 0;
        bool                                       defaultColor = true;
        float                                      x = 0.0F;
        float                                      width = 0.0F;
    };

    struct Line
    {
        std::vector<Piece> pieces;
        float              width = 0.0F;
    };

    ImGuiMCP::ImFont* ResolveFont()
    {
        const auto& name = NT::Config().font;
        if (!name.empty()) {
            auto* io = ImGuiMCP::GetIO();
            if (io && io->Fonts) {
                const auto& fonts = io->Fonts->Fonts;
                for (int i = 0; i < fonts.Size; ++i) {
                    const char* debugName = ImGuiMCP::ImFontManger::GetDebugName(fonts.Data[i]);
                    if (debugName && name == debugName) {
                        return fonts.Data[i];
                    }
                }
            }
        }
        return ImGuiMCP::GetFont();
    }

    // A line in another alphabet that no loaded font has (SMF loads only the
    // Character Glyphs chosen in its settings); shown as a hint in the menu.
    // Set by a frame with such a line, cleared by a frame whose lines in
    // other alphabets all found a font; otherwise kept, so the hint is still
    // there when the menu is opened after the line has faded.
    std::atomic<bool> g_missingGlyphs{ false };

    // Not checked by HasGlyphs: general punctuation (… and the like) and
    // the replacement for broken UTF-8.
    constexpr char32_t kPunctuationFirst = 0x2000;
    constexpr char32_t kPunctuationLast = 0x206F;
    constexpr char32_t kReplacementChar = 0xFFFD;

    // True when a_font has a glyph for every letter of a_runs. ASCII, icon
    // runs, general punctuation (… and the like), code points beyond the
    // 16-bit ImWchar and broken UTF-8 are not checked: no alphabet font
    // changes how they show.
    using FindGlyphFn = const ImGuiMCP::ImFontGlyph* (*)(ImGuiMCP::ImFont*, ImGuiMCP::ImWchar);

    FindGlyphFn FindGlyph()
    {
        static const auto find = GetMenuFrameworkFunction<FindGlyphFn>("ImFont_FindGlyphNoFallback");
        return find;
    }

    bool HasGlyphs(ImGuiMCP::ImFont* a_font, const std::vector<NT::Markup::Run>& a_runs)
    {
        const auto find = FindGlyph();
        if (!find || !a_font) {
            return true;
        }
        for (const auto& run : a_runs) {
            if (!run.iconFace.empty()) {
                continue;
            }
            for (std::size_t i = 0; i < run.text.size();) {
                const auto code = NT::Text::NextCodePoint(run.text, i);
                if (code < 0x80 || code > 0xFFFF || (code >= kPunctuationFirst && code <= kPunctuationLast) || code == kReplacementChar) {
                    continue;
                }
                if (!find(a_font, static_cast<ImGuiMCP::ImWchar>(code))) {
                    return false;
                }
            }
        }
        return true;
    }

    // How the lines of one frame fared with FontFor.
    struct GlyphCheck
    {
        bool fallback = false;  // a line switched to another font
        bool missing = false;   // a line no font fits
    };

    // The chosen font, or for a line it lacks letters of the framework's
    // default font or else the first atlas font that has them all (SMF's
    // language fonts: RU, PL, CN, ...). Only that line switches; a line no
    // font fits stays in the chosen one. A candidate needs Latin letters too
    // (HasGlyphs skips ASCII), so an icon font never takes a line.
    ImGuiMCP::ImFont* FontFor(const std::vector<NT::Markup::Run>& a_runs, ImGuiMCP::ImFont* a_chosen, GlyphCheck& a_check)
    {
        if (HasGlyphs(a_chosen, a_runs)) {
            return a_chosen;
        }
        const auto fits = [&](ImGuiMCP::ImFont* a_font) {
            return a_font && a_font != a_chosen && FindGlyph()(a_font, 'a') && HasGlyphs(a_font, a_runs);
        };
        auto* found = fits(ImGuiMCP::GetFont()) ? ImGuiMCP::GetFont() : nullptr;
        if (auto* io = ImGuiMCP::GetIO(); !found && io && io->Fonts) {
            const auto& fonts = io->Fonts->Fonts;
            for (int i = 0; i < fonts.Size && !found; ++i) {
                found = fits(fonts.Data[i]) ? fonts.Data[i] : nullptr;
            }
        }
        (found ? a_check.fallback : a_check.missing) = true;
        return found ? found : a_chosen;
    }

    float Measure(ImGuiMCP::ImFont* a_font, float a_size, std::string_view a_text)
    {
        if (a_text.empty()) {
            return 0.0F;
        }
        return ImGuiMCP::ImFontManger::CalcTextSizeA(a_font, a_size, FLT_MAX, 0.0F, a_text.data(), a_text.data() + a_text.size(), nullptr).x;
    }

    // Word wrap over colored runs. A word longer than the line still gets
    // a line of its own rather than being cut. Icon-font runs become one
    // piece per glyph when a_icons is on and IconFont knows the glyph.
    std::vector<Line> Layout(const std::vector<NT::Markup::Run>& a_runs, int a_count, ImGuiMCP::ImFont* a_font, float a_size, float a_maxWidth,
        bool a_icons)
    {
        std::vector<Line> lines(1);
        const float       space = Measure(a_font, a_size, " ");
        bool              pendingSpace = false;

        const auto place = [&](std::string_view a_word, const NT::Markup::Run* a_run, std::optional<NT::IconFont::GlyphImage> a_icon = std::nullopt) {
            const float width = a_icon ? a_icon->aspect * a_size : Measure(a_font, a_size, a_word);
            auto*       line = &lines.back();
            const float gap = (pendingSpace && !line->pieces.empty()) ? space : 0.0F;
            if (!line->pieces.empty() && line->width + gap + width > a_maxWidth) {
                lines.emplace_back();
                line = &lines.back();
            }
            const float x = line->pieces.empty() ? 0.0F : line->width + gap;
            Piece       piece;
            piece.text = std::string(a_word);
            piece.icon = a_icon;
            piece.x = x;
            piece.width = width;
            if (a_run && a_run->rgb) {
                piece.rgb = *a_run->rgb;
                piece.defaultColor = false;
            }
            line->pieces.push_back(std::move(piece));
            line->width = x + width;
            pendingSpace = false;
        };

        for (const auto& run : a_runs) {
            if (run.lineBreak && !lines.back().pieces.empty()) {
                lines.emplace_back();
                pendingSpace = false;
            }
            std::size_t i = 0;
            const auto& text = run.text;
            if (!run.iconFace.empty()) {
                while (i < text.size()) {
                    const auto code = NT::Text::NextCodePoint(text, i);
                    if (code == U' ' || code == U'\t') {
                        pendingSpace = true;
                    } else if (auto icon = a_icons ? NT::IconFont::Get(run.iconFace, code, a_size) : std::nullopt) {
                        place({}, &run, icon);
                    }
                }
                continue;
            }
            while (i < text.size()) {
                if (text[i] == ' ' || text[i] == '\t') {
                    pendingSpace = true;
                    ++i;
                    continue;
                }
                const auto end = text.find_first_of(" \t", i);
                const auto word = std::string_view(text).substr(i, end == std::string::npos ? std::string::npos : end - i);
                place(word, &run);
                i += word.size();
            }
        }
        if (a_count > 1) {
            pendingSpace = true;
            place(std::format("(x{})", a_count), nullptr);
        }
        if (lines.back().pieces.empty() && lines.size() > 1) {
            lines.pop_back();
        }
        return lines;
    }

    // Fully visible time of a line: its own (History slider) or the general one.
    float Duration(const NT::Capture::Entry& a_entry, const NT::Settings& a_settings)
    {
        return a_entry.duration.value_or(a_settings.duration);
    }

    float Lifetime(const NT::Capture::Entry& a_entry, const NT::Settings& a_settings)
    {
        return a_settings.fadeIn + Duration(a_entry, a_settings) + a_settings.fadeOut;
    }

    float Alpha(const NT::Capture::Entry& a_entry, const NT::Settings& a_settings)
    {
        if (!a_entry.started) {
            return 0.0F;
        }
        const float age = a_entry.age;
        if (a_settings.fadeIn > 0.0F && age < a_settings.fadeIn) {
            return age / a_settings.fadeIn;
        }
        const float fadeStart = a_settings.fadeIn + Duration(a_entry, a_settings);
        if (age <= fadeStart) {
            return 1.0F;
        }
        if (a_settings.fadeOut <= 0.0F) {
            return 0.0F;
        }
        return std::clamp(1.0F - (age - fadeStart) / a_settings.fadeOut, 0.0F, 1.0F);
    }

    ImGuiMCP::ImU32 Color(const Piece& a_piece, const NT::Settings& a_settings, float a_alpha)
    {
        const float alpha = a_settings.textColor[3] * a_alpha;
        if (!a_piece.defaultColor) {
            return ImGuiMCP::ColorConvertFloat4ToU32(NT::Overlay::RgbColor(a_piece.rgb, alpha));
        }
        return ImGuiMCP::ColorConvertFloat4ToU32({ a_settings.textColor[0], a_settings.textColor[1], a_settings.textColor[2], alpha });
    }

    // Menus the lines would be drawn over. The vanilla ones are checked by
    // name, not by GameIsPaused: Skyrim Souls and similar mods keep these
    // unpaused. Any other menu that pauses the game counts too, so mod menus
    // (SKSE's CustomMenu, used by SkyUILib and Skyrim Unbound Reborn) do not
    // get lines drawn over them that never age. Left out, as before: small
    // vanilla popups and panels (message box, tutorial, favorites), where
    // the lines keep showing (paused), and everything while the framework's
    // settings window is open (it keeps its preview lines).
    //
    // The pausing menus are looked up in a UI task after every menu opened
    // or closed, not here: this runs on the framework's render callback,
    // and the game changes UI::menuStack while it opens and closes menus.
    std::atomic<bool> g_pausingMenuOpen{ false };

    // UI task: a menu other than the small popups pauses the game.
    void UpdatePausingMenuOpen()
    {
        auto* ui = RE::UI::GetSingleton();
        if (!ui) {
            return;
        }
        const RE::GPtr<RE::IMenu> popups[] = { ui->GetMenu(RE::MessageBoxMenu::MENU_NAME),
            ui->GetMenu(RE::TutorialMenu::MENU_NAME), ui->GetMenu(RE::FavoritesMenu::MENU_NAME) };
        const bool open = std::ranges::any_of(ui->menuStack, [&](const RE::GPtr<RE::IMenu>& a_menu) {
            return a_menu && a_menu->PausesGame() &&
                   std::ranges::none_of(popups, [&](const RE::GPtr<RE::IMenu>& a_popup) { return a_menu == a_popup; });
        });
        if (g_pausingMenuOpen.exchange(open) != open) {
            logs::debug("Pausing menu {}", open ? "open" : "closed");
        }
    }

    // As a task, so the stack is read once the game is done changing it,
    // whether the event comes before or after that.
    class MenuWatcher final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
    {
    public:
        RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent*, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
        {
            SKSE::GetTaskInterface()->AddUITask(UpdatePausingMenuOpen);
            return RE::BSEventNotifyControl::kContinue;
        }
    };
    MenuWatcher g_menuWatcher;

    bool FullScreenMenuOpen(RE::UI* a_ui)
    {
        static constexpr std::string_view kMenus[] = { RE::InventoryMenu::MENU_NAME, RE::MagicMenu::MENU_NAME,
            RE::MapMenu::MENU_NAME, RE::StatsMenu::MENU_NAME, RE::ContainerMenu::MENU_NAME, RE::BarterMenu::MENU_NAME,
            RE::GiftMenu::MENU_NAME, RE::JournalMenu::MENU_NAME, RE::TweenMenu::MENU_NAME, RE::CraftingMenu::MENU_NAME,
            RE::LockpickingMenu::MENU_NAME, RE::BookMenu::MENU_NAME, RE::SleepWaitMenu::MENU_NAME, RE::TrainingMenu::MENU_NAME,
            RE::LevelUpMenu::MENU_NAME, RE::Console::MENU_NAME, RE::RaceSexMenu::MENU_NAME };
        if (std::ranges::any_of(kMenus, [&](std::string_view a_name) { return a_ui->IsMenuOpen(a_name); })) {
            return true;
        }
        if (SKSEMenuFramework::IsAnyBlockingWindowOpened()) {
            return false;
        }
        return g_pausingMenuOpen;
    }

    bool HudVisible(RE::UI* a_ui)
    {
        // IsShowingMenus: false while the console's TM hides all menus.
        if (!a_ui->IsShowingMenus() || a_ui->IsMenuOpen(RE::MainMenu::MENU_NAME) || a_ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME)) {
            return false;
        }
        const auto hud = a_ui->GetMenu(RE::HUDMenu::MENU_NAME);
        return hud && hud->uiMovie && hud->uiMovie->GetVisible();
    }

    // Advances ages, starts queued entries, enforces the visible limit and
    // drops finished lines. Returns the entries to draw (copied out of the lock).
    std::vector<NT::Capture::Entry> Tick(float a_dt, const NT::Settings& a_settings)
    {
        std::vector<NT::Capture::Entry> visible;
        NT::Capture::Visit([&](std::deque<NT::Capture::Entry>& a_entries) {
            const NT::Capture::Entry* previous = nullptr;
            for (auto& entry : a_entries) {
                if (entry.hidden) {
                    // Never drawn and never holds up the queue; it only
                    // stays for its lifetime so a second half can merge.
                    entry.started = true;
                    entry.age += a_dt;
                    continue;
                }
                if (!entry.started) {
                    entry.started = a_settings.immediate || !previous || !previous->started || previous->age >= a_settings.queueDelay;
                    if (!entry.started) {
                        break;  // queue mode: later entries wait as well
                    }
                } else {
                    entry.age += a_dt;
                }
                previous = &entry;
            }

            // Visible limit: the oldest lines beyond MaxVisible start fading.
            int shown = 0;
            for (auto it = a_entries.rbegin(); it != a_entries.rend(); ++it) {
                if (!it->started || it->hidden) {
                    continue;
                }
                if (++shown > a_settings.maxVisible) {
                    it->age = std::max(it->age, a_settings.fadeIn + Duration(*it, a_settings));
                }
            }

            std::erase_if(a_entries, [&](const NT::Capture::Entry& a_entry) {
                return a_entry.started && a_entry.age >= Lifetime(a_entry, a_settings);
            });
            for (const auto& entry : a_entries) {
                if (entry.started && !entry.hidden) {
                    visible.push_back(entry);
                }
            }
        });
        return visible;
    }

    void DrawText(ImGuiMCP::ImDrawList* a_list, ImGuiMCP::ImFont* a_font, float a_size, ImVec2 a_pos, const Piece& a_piece,
        const NT::Settings& a_settings, float a_alpha)
    {
        const char* begin = a_piece.text.c_str();
        const char* end = begin + a_piece.text.size();
        const auto  shadow = ImGuiMCP::ColorConvertFloat4ToU32({ 0.0F, 0.0F, 0.0F, 0.85F * a_alpha * a_settings.textColor[3] });
        // Whole pixels: ImGui truncates each text start, so a fractional
        // offset came out 1 or 2 px depending on the line's y (shadow visible
        // on some lines, hidden under the text on others).
        const float o = std::max(1.0F, std::round(a_size / 18.0F));
        // Icons: the white glyph image tinted like text, its box one line high.
        const auto draw = [&](float a_dx, float a_dy, ImGuiMCP::ImU32 a_color) {
            const ImVec2 pos{ a_pos.x + a_dx, a_pos.y + a_dy };
            if (a_piece.icon) {
                ImGuiMCP::ImDrawListManager::AddImage(a_list, a_piece.icon->texture, pos, { pos.x + a_piece.width, pos.y + a_size },
                    a_piece.icon->uv0, a_piece.icon->uv1, a_color);
            } else {
                ImGuiMCP::ImDrawListManager::AddText(a_list, a_font, a_size, pos, a_color, begin, end);
            }
        };
        if (a_settings.effect == NT::TextEffect::kShadow) {
            draw(o, o, shadow);
        } else if (a_settings.effect == NT::TextEffect::kOutline) {
            for (const auto& [dx, dy] : { std::pair{ -o, 0.0F }, { o, 0.0F }, { 0.0F, -o }, { 0.0F, o }, { -o, -o }, { o, o }, { -o, o }, { o, -o } }) {
                draw(dx, dy, shadow);
            }
        }
        draw(0.0F, 0.0F, Color(a_piece, a_settings, a_alpha));
    }

    struct Block
    {
        std::vector<Line> lines;
        float             alpha;
        ImGuiMCP::ImFont* font;  // the chosen one or FontFor's fallback
    };

    // Text size and spacing for the current screen, scaled from 1080p.
    struct Metrics
    {
        ImGuiMCP::ImFont* font;
        float             size;
        float             lineHeight;
        float             maxWidth;
    };

    Metrics MetricsFor(const NT::Settings& a_settings, ImVec2 a_screen)
    {
        const float scale = a_screen.y > 0.0F ? a_screen.y / NT::kReferenceHeight : 1.0F;
        Metrics     metrics;
        metrics.font = ResolveFont();
        metrics.size = a_settings.fontSize * scale;
        metrics.lineHeight = metrics.size + a_settings.lineSpacing * scale;
        metrics.maxWidth = std::max(50.0F, a_settings.maxWidth * a_screen.x);
        return metrics;
    }

    // Horizontal shift that turns the anchor into the left edge of a line
    // (or block) a_width wide.
    float AlignOffset(NT::Align a_align, float a_width)
    {
        switch (a_align) {
        case NT::Align::kCenter:
            return -a_width * 0.5F;
        case NT::Align::kRight:
            return -a_width;
        default:
            return 0.0F;
        }
    }

    // Lays out the entries (or the sample lines while positioning with
    // nothing to show) in drawing order.
    std::vector<Block> BuildBlocks(const std::vector<NT::Capture::Entry>& a_entries, bool a_positioning, const Metrics& a_metrics,
        const NT::Settings& a_settings)
    {
        std::vector<Block> blocks;
        GlyphCheck         check;
        if (a_positioning && a_entries.empty()) {
            const auto& strings = NT::Translation::S();
            for (const auto* sample : { &strings.sample1, &strings.sample2 }) {
                const auto  runs = NT::Markup::Parse(*sample);
                auto* const font = FontFor(runs, a_metrics.font, check);
                blocks.push_back({ Layout(runs, 1, font, a_metrics.size, a_metrics.maxWidth, false), 1.0F, font });
            }
        } else {
            for (const auto& entry : a_entries) {
                auto* const font = FontFor(entry.runs, a_metrics.font, check);
                blocks.push_back({ Layout(entry.runs, entry.count, font, a_metrics.size, a_metrics.maxWidth, a_settings.drawIconFonts), Alpha(entry, a_settings), font });
            }
        }
        if (check.missing || check.fallback) {
            g_missingGlyphs = check.missing;
        }
        if (a_settings.newestOnTop) {
            std::ranges::reverse(blocks);
        }
        return blocks;
    }

    // The widest line (screen pixels), at least a small box to grab.
    float FrameWidth(const std::vector<Block>& a_blocks)
    {
        float width = kDragMinWidth;
        for (const auto& block : a_blocks) {
            for (const auto& line : block.lines) {
                width = std::max(width, line.width);
            }
        }
        return width;
    }

    // A line that would reach past a screen edge (anchored near the edge it
    // grows towards, or MaxWidth raised later) is moved onto the screen.
    void DrawBlocks(ImGuiMCP::ImDrawList* a_list, const std::vector<Block>& a_blocks, ImVec2 a_anchor, float a_screenWidth,
        const Metrics& a_metrics, const NT::Settings& a_settings)
    {
        float y = a_anchor.y;
        for (const auto& block : a_blocks) {
            for (const auto& line : block.lines) {
                const float x = NT::KeepOnScreen(a_anchor.x + AlignOffset(a_settings.align, line.width), line.width, a_screenWidth);
                if (a_settings.backgroundAlpha > 0.0F && block.alpha > 0.0F) {
                    const float pad = a_metrics.size * 0.25F;
                    ImGuiMCP::ImDrawListManager::AddRectFilled(a_list, { x - pad, y - pad * 0.5F },
                        { x + line.width + pad, y + a_metrics.size + pad * 0.5F },
                        ImGuiMCP::ColorConvertFloat4ToU32({ 0.0F, 0.0F, 0.0F, a_settings.backgroundAlpha * block.alpha }), pad, 0);
                }
                for (const auto& piece : line.pieces) {
                    DrawText(a_list, block.font, a_metrics.size, { x + piece.x, y }, piece, a_settings, block.alpha);
                }
                y += a_metrics.lineHeight;
            }
        }
    }

    // Places the lines' block with its left edge at a_left and its top at
    // a_top (screen pixels). With AutoAlign the alignment follows the block's
    // center: left third left-aligned, right third right-aligned (lines grow
    // away from the screen edge), else centered; a fixed alignment from the
    // menu stays. posX is the anchor of that alignment.
    void PlaceLines(NT::Settings& a_settings, float a_left, float a_top, float a_width, ImVec2 a_screen)
    {
        if (a_settings.autoAlign) {
            a_settings.align = NT::AutoAlignFor((a_left + a_width * 0.5F) / a_screen.x);
        }
        const float left = NT::KeepOnScreen(a_left, a_width, a_screen.x);
        a_settings.posX = std::clamp((left - AlignOffset(a_settings.align, a_width)) / a_screen.x, NT::Limits::kPos.min, NT::Limits::kPos.max);
        a_settings.posY = std::clamp(a_top / a_screen.y, NT::Limits::kPos.min, NT::Limits::kPos.max);
    }

    // A center group's placement: a_from moved by a_delta screen pixels.
    void MoveCenter(NT::CenterPlacement& a_place, const NT::CenterPlacement& a_from, ImVec2 a_delta,
        const NT::CenterNotifications::Geometry& a_geometry)
    {
        a_place.x = std::clamp(a_from.x + a_delta.x / a_geometry.pxPerUnitX, NT::Limits::kCenterX.min, NT::Limits::kCenterX.max);
        a_place.y = std::clamp(a_from.y + a_delta.y / a_geometry.pxPerUnitY, NT::Limits::kCenterY.min, NT::Limits::kCenterY.max);
    }

    // Layout editor: the lines' frame and a labelled box per center group
    // (where its title line shows). The topmost frame under the mouse takes
    // the gesture: center boxes above the lines, Locations on top (the group
    // most players move), so dragging one off the pile brings the next up.
    // Left drag moves (saved on release), the wheel resizes (lines: font
    // size; boxes: scale), arrow keys move the last clicked frame (both
    // saved shortly after), right-click puts it back.

    void HandleLayoutEditor(ImGuiMCP::ImDrawList* a_list, const std::vector<Block>& a_blocks, ImVec2 a_anchor, ImVec2 a_screen,
        const Metrics& a_metrics, NT::Settings& a_settings)
    {
        float blockHeight = 0.0F;
        for (const auto& block : a_blocks) {
            blockHeight += a_metrics.lineHeight * static_cast<float>(block.lines.size());
        }
        // Lines handle: the block's bounds (at least a small box at the
        // anchor), kept on screen like the lines themselves.
        const float width = FrameWidth(a_blocks);
        const float height = std::max(blockHeight, a_metrics.lineHeight);
        const float left = NT::KeepOnScreen(a_anchor.x + AlignOffset(a_settings.align, width), width, a_screen.x);
        g_editorWidth = width / a_screen.x;
        const std::pair<ImVec2, ImVec2> lines{ { left - kDragPadding, a_anchor.y - kDragPadding },
            { left + width + kDragPadding, a_anchor.y + height + kDragPadding } };

        const auto geometry = NT::CenterNotifications::GetGeometry();
        std::array<std::pair<ImVec2, ImVec2>, NT::kCenterGroups> boxes{};
        for (std::size_t i = 0; geometry.valid && i < NT::kCenterGroups; ++i) {
            const auto r = geometry.TitleRect(a_settings.center[i]);
            boxes[i] = { { r[0], r[1] }, { r[2], r[3] } };
        }

        // The frame under the mouse: center boxes in group order (0 on top),
        // then the lines.
        const auto mouse = ImGuiMCP::GetMousePos();
        Target      hovered = Target::kNone;
        std::size_t hoveredGroup = 0;
        if (!ImGuiMCP::IsWindowHovered(ImGuiMCP::ImGuiHoveredFlags_AnyWindow)) {
            for (std::size_t i = 0; geometry.valid && i < NT::kCenterGroups && hovered == Target::kNone; ++i) {
                if (Contains(boxes[i], mouse)) {
                    hovered = Target::kCenter;
                    hoveredGroup = i;
                }
            }
            if (hovered == Target::kNone && Contains(lines, mouse)) {
                hovered = Target::kLines;
            }
        }

        if (g_dragTarget == Target::kNone && hovered != Target::kNone) {
            auto* place = hovered == Target::kCenter ? &a_settings.center[hoveredGroup] : nullptr;
            if (ImGuiMCP::IsMouseClicked(0)) {
                g_dragTarget = hovered;
                g_dragGroup = hoveredGroup;
                g_selected = hovered;
                g_selectedGroup = hoveredGroup;
                g_grabMouse = mouse;
                g_grabLines = { left, a_anchor.y };
                g_grabPlace = place ? *place : NT::CenterPlacement{};
            } else if (ImGuiMCP::IsMouseClicked(1)) {
                if (place) {
                    *place = {};  // back to the HUD's own spot and size (Vanilla or a UI mod)
                } else {
                    const NT::Settings defaults;
                    a_settings.posX = defaults.posX;
                    a_settings.posY = defaults.posY;
                    if (a_settings.autoAlign) {
                        a_settings.align = defaults.align;
                    } else {
                        // Fixed alignment: the block at the default left edge,
                        // anchored as the player chose.
                        a_settings.posX = std::clamp(defaults.posX + NT::AnchorShare(a_settings.align) * width / a_screen.x,
                            NT::Limits::kPos.min, NT::Limits::kPos.max);
                    }
                }
                NT::SaveSettings();
            } else if (const float wheel = ImGuiMCP::GetIO()->MouseWheel; wheel != 0.0F) {
                if (place) {
                    place->scale = std::clamp(place->scale + wheel * kCenterScaleStep, NT::Limits::kCenterScale.min, NT::Limits::kCenterScale.max);
                } else {
                    a_settings.fontSize = std::clamp(a_settings.fontSize + wheel * kFontSizeStep, NT::Limits::kFontSize.min, NT::Limits::kFontSize.max);
                }
                g_saveAt = ImGuiMCP::GetTime() + kDeferredSaveDelay;  // one file write per scroll, not per notch
            }
        }

        if (g_dragTarget != Target::kNone) {
            const ImVec2 delta{ mouse.x - g_grabMouse.x, mouse.y - g_grabMouse.y };
            if (ImGuiMCP::IsMouseDown(0)) {
                if (g_dragTarget == Target::kLines) {
                    PlaceLines(a_settings, g_grabLines.x + delta.x, g_grabLines.y + delta.y, width, a_screen);
                } else if (geometry.valid) {
                    MoveCenter(a_settings.center[g_dragGroup], g_grabPlace, delta, geometry);
                }
            } else {
                logs::info("Layout editor: {} moved", g_dragTarget == Target::kLines ? "lines" : NT::kCenterKeys[g_dragGroup]);
                g_dragTarget = Target::kNone;
                NT::SaveSettings();
            }
        }
        // Arrow keys: fine moves of the selected frame, one pixel (Shift: ten).
        if (g_dragTarget == Target::kNone) {
            // SMF passes the arrows to ImGui but not Shift, so ask Windows.
            const bool  shift = (::GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            const float step = shift ? kArrowStepShift : kArrowStep;
            const ImVec2 move{ (ImGuiMCP::IsKeyPressed(ImGuiMCP::ImGuiKey_RightArrow) ? step : 0.0F) -
                                   (ImGuiMCP::IsKeyPressed(ImGuiMCP::ImGuiKey_LeftArrow) ? step : 0.0F),
                (ImGuiMCP::IsKeyPressed(ImGuiMCP::ImGuiKey_DownArrow) ? step : 0.0F) -
                    (ImGuiMCP::IsKeyPressed(ImGuiMCP::ImGuiKey_UpArrow) ? step : 0.0F) };
            if (move.x != 0.0F || move.y != 0.0F) {
                if (g_selected == Target::kLines) {
                    PlaceLines(a_settings, left + move.x, a_anchor.y + move.y, width, a_screen);
                } else if (geometry.valid) {
                    auto& place = a_settings.center[g_selectedGroup];
                    MoveCenter(place, place, move, geometry);
                }
                g_saveAt = ImGuiMCP::GetTime() + kDeferredSaveDelay;
            }
        }
        if (g_saveAt > 0.0 && ImGuiMCP::GetTime() >= g_saveAt) {
            g_saveAt = 0.0;
            NT::SaveSettings();
        }

        // Held or hovered (or, with nothing under the mouse, the selection
        // the arrow keys move) is drawn bright.
        const auto active = [&](Target a_target, std::size_t a_group) {
            const Target held = g_dragTarget != Target::kNone ? g_dragTarget : hovered != Target::kNone ? hovered : g_selected;
            const std::size_t group = g_dragTarget != Target::kNone ? g_dragGroup : hovered != Target::kNone ? hoveredGroup : g_selectedGroup;
            return held == a_target && (a_target != Target::kCenter || group == a_group);
        };

        const bool linesActive = active(Target::kLines, 0);
        ImGuiMCP::ImDrawListManager::AddRect(a_list, lines.first, lines.second, Rgba(kLinesFrameRgb, linesActive ? 1.0F : 0.6F), 4.0F, 0,
            linesActive ? 2.5F : 1.5F);
        ImGuiMCP::ImDrawListManager::AddCircleFilled(a_list, a_anchor, 4.0F, Rgba(kLinesFrameRgb, linesActive ? 1.0F : 0.6F), 12);

        // Drawn bottom to top. A dark title bar hides the labels of the boxes
        // below, so only the top one reads; the inside stays see-through.
        const float barHeight = ImGuiMCP::GetTextLineHeight() + 2.0F * kCenterLabelPad;
        for (std::size_t i = NT::kCenterGroups; geometry.valid && i-- > 0;) {
            const auto& [min, max] = boxes[i];
            const bool  on = active(Target::kCenter, i);
            const auto  color = Rgba(kCenterBoxRgb, on ? 1.0F : 0.7F);
            ImGuiMCP::ImDrawListManager::AddRectFilled(a_list, min, max, Rgba(kCenterFillRgb, 0.2F), 4.0F, 0);
            ImGuiMCP::ImDrawListManager::AddRectFilled(a_list, min, { max.x, std::min(max.y, min.y + barHeight) }, Rgba(kCenterFillRgb, 0.9F), 4.0F, 0);
            ImGuiMCP::ImDrawListManager::AddRect(a_list, min, max, color, 4.0F, 0, on ? 2.5F : 1.5F);
            ImGuiMCP::ImDrawListManager::AddText(a_list, { min.x + 1.5F * kCenterLabelPad, min.y + kCenterLabelPad }, color, CenterName(i).c_str(), nullptr);
        }
    }

    void __stdcall Render()
    {
        auto* ui = RE::UI::GetSingleton();
        auto* io = ImGuiMCP::GetIO();
        if (!ui || !io) {
            return;
        }
        auto&      s = NT::Config();
        const bool positioning = g_positioning.load();
        if (!s.enabled && !positioning) {
            NT::Capture::ClearActive("plugin switched off");  // no stale lines when it is switched back on
            return;
        }
        if (!positioning && !HudVisible(ui)) {
            return;
        }
        // While the framework's own menu is open the lines stay visible as a
        // preview for the settings.
        const bool inMenu = !positioning && FullScreenMenuOpen(ui);
        // ShowInMenus leaves out the journal (pause menu, quests) unless
        // ShowOverJournal is on: Vanilla hides the lines there.
        const bool overMenu = s.showInMenus && (s.showOverJournal || !ui->IsMenuOpen(RE::JournalMenu::MENU_NAME));
        if (inMenu && !overMenu && !SKSEMenuFramework::IsAnyBlockingWindowOpened()) {
            return;  // lines wait (and do not age) until the menu closes
        }

        // Paused, lines do not age. With ShowInMenus a full-screen menu
        // (barter, inventory) pauses the game, so they age anyway: frozen at
        // age 0 they would stay fully transparent (fade-in) until it closes.
        const float dt = ui->GameIsPaused() && !positioning && !(inMenu && overMenu) ? 0.0F : io->DeltaTime;
        const auto  entries = Tick(dt, s);

        const auto  screen = io->DisplaySize;
        const auto  metrics = MetricsFor(s, screen);

        const auto   blocks = BuildBlocks(entries, positioning, metrics, s);
        const ImVec2 anchor{ s.posX * screen.x, s.posY * screen.y };
        auto*        list = ImGuiMCP::GetBackgroundDrawList();
        DrawBlocks(list, blocks, anchor, screen.x, metrics, s);

        if (positioning) {
            HandleLayoutEditor(list, blocks, anchor, screen, metrics, s);
        } else {
            g_dragTarget = Target::kNone;
        }
    }
}

namespace NT::Overlay
{
    void Initialize()
    {
        if (auto* ui = RE::UI::GetSingleton()) {
            ui->AddEventSink<RE::MenuOpenCloseEvent>(&g_menuWatcher);
            SKSE::GetTaskInterface()->AddUITask(UpdatePausingMenuOpen);  // the menus open right now
        }
        SKSEMenuFramework::AddHudElement(Render);
        logs::info("Registered HUD element");
    }

    void SetPositioning(bool a_on)
    {
        g_positioning = a_on;
        g_editorWidth = 0.0F;
        if (!a_on) {
            g_dragTarget = Target::kNone;
            g_saveAt = 0.0;  // the caller saves when the editor closes
        }
    }


    bool IsPositioning()
    {
        return g_positioning.load();
    }

    float BlockWidth()
    {
        if (g_positioning.load() && g_editorWidth > 0.0F) {
            return g_editorWidth;
        }
        const auto& s = NT::Config();
        const auto* io = ImGuiMCP::GetIO();
        if (!io || io->DisplaySize.x <= 0.0F) {
            return s.maxWidth;
        }
        const auto screen = io->DisplaySize;
        return FrameWidth(BuildBlocks({}, true, MetricsFor(s, screen), s)) / screen.x;
    }

    bool MissingGlyphs()
    {
        return g_missingGlyphs.load();
    }

    std::vector<std::string> FontNames()
    {
        std::vector<std::string> names;
        auto*                    io = ImGuiMCP::GetIO();
        if (!io || !io->Fonts) {
            return names;
        }
        const auto& fonts = io->Fonts->Fonts;
        for (int i = 0; i < fonts.Size; ++i) {
            const char* name = ImGuiMCP::ImFontManger::GetDebugName(fonts.Data[i]);
            if (name && *name && std::ranges::find(names, name) == names.end()) {
                names.emplace_back(name);
            }
        }
        return names;
    }
}
