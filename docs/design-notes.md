# Notification Tweaks: design notes

SKSE plugin (CommonLibSSE-NG, alandtse `ng`, 13.1.0) that takes the plain
HUD notifications (`Debug.Notification`, `Message.Show` without a box,
`ShowHUDMessage` from other plugins) away from the Vanilla HUD and draws
them itself on the SKSE Menu Framework HUD layer. Verified on Skyrim SE
1.7.104 in the SkyrimAE instance (2026-10-27).

## Capture (src/Capture.cpp)

- Main path (1.4.0): a call-site hook (`write_call<5>`) on the one call in
  Vanilla's `HUDMenu::ProcessMessage` that hands a notification line to
  the HUD movie: `GFxValue::ObjectInterface::Invoke` with the method
  "ShowMessage" and the text as the only argument. Only the
  `kNotification` case of the function's switch reaches it. Every other
  mod's `ProcessMessage` hook (vtable slot 0x4) has run by then, in
  whatever order they were written, so the line is final: ChatBox
  (Nexus 169429) has read it, I'm Using This Now (Nexus 197152) has
  replaced its text. A taken line skips the Invoke (Vanilla never sees
  it); disabled, it is only recorded in the history and passed on.
  Verified in game on SE 1.5.97, AE 1.6.1170 and 1.7.104, including both
  mods above.
- The call site, per runtime: `HUDMenu::ProcessMessage` is ID 50718 (SE)
  / 51612 (AE), the call sits at +0x65E (SE 1.5.97) / +0x686 (AE 1.6.1170
  and 1.7.104) and goes to Invoke, ID 80233 / 82256; `lea r9, "ShowMessage"`
  is 0x15 bytes before it. `FindShowMessageCall` checks all of that
  before writing, and only on versions whose Address Library has both
  IDs (checked: every SE 1.5 and AE 1.6/1.7 library; a missing ID would
  stop the game, NG's lookup does not fail softly). Re-deriving it for a
  new runtime: read `HUDMenu::ProcessMessage` from the running game (the
  vtable slot before any hook; the SE exe is encrypted on disk, so read
  memory), find `lea r9, [rip+X]` with X pointing at `"ShowMessage\0"` (the name and its terminator)
  followed by an `E8` call, and take offset = call - function start,
  distance = call - lea, callee ID from the Address Library.
- Fallback when the check fails (VR, an unknown runtime, or another mod
  already patched that call): the `HUDMenu::ProcessMessage` vtable hook
  takes `kNotification` lines and reports them handled. Mods hooking it
  later wrap around it and still see each line; a DLL that hooked before us is only
  logged ("already hooked by") and does not see taken lines.
- All hooks are written in `SKSEPlugin_Load` and stay inert until
  `Activate()` at `kDataLoaded` (only with SKSE Menu Framework present).
- Removed in 1.3.2: 1.3.1 passed taken lines on to an earlier vtable hook
  and then removed the entry Vanilla added to the HUD movie's queue
  (`HUDMovieBaseInstance.MessagesInstance.MessageArray`). With I'm Using
  This Now (hooked at load, before us) every notification then showed
  twice. Do not bring it back; the call-site hook makes it unnecessary.
  Vanilla never routes these lines through
  `HUDNotifications::ProcessMessage` or its native queue; both were tried.
- B612 (Nexus 127701) NotificationManager (src/B612.*): mods register
  texts in ActionScript (b612_notificationmanager.swf, injected into the
  HUD movie as `_root.b612_notificationmanager`) to hide a line or get a
  mod event for it (Feeding Perk Notification, Nexus 128242). B612 wraps
  `MessagesBlock.Update` and scans Vanilla's `MessageArray`, which never
  sees a line we take. So `Take` first reads B612's `searchItems` from the
  HUD movie and applies its `isMatch` (exact `text`, or `before`/`after`
  as start/end; first item wins): a match is not shown, is listed in the
  history (like a line the player hid, and like with capture off) and,
  with a callback, sends the SKSE mod event (callback, line, 0, no sender), as
  `skse.SendModEvent` would. Repeats of a claimed line stack onto its
  history row (stacking on; no time limit, a claimed line has no
  lifetime). The engine's repeat filter keeps the entries it held at the
  claim for its 5 s window, through the clears after other lines:
  cleared, a repeat Vanilla drops would get through and send the mod
  event twice. Limits: a line taken between the claimed line's send and
  its claim has already cleared that entry, and a normal line sent in
  the same batch is kept too, so its repeats are dropped by the engine
  for 5 s instead of stacking. An item with an empty `text` goes by
  `before`/`after` (`EnclosesWith` passes "" as the text). Checked
  2026-11-21 on SE 1.5.97 and AE 1.6.1170 through DevBench (item
  registered with an event, `Debug.Notification` 1 s apart): claimed
  line, other line, claimed line sent the mod event twice on 1.4.5 and
  once with the fix; after 6 s it is sent again; repeats log "stacked in
  the history"; an `EnclosesWith` item matches, its near miss shows.
  Disassembled from B612 1.0.27. Checked in
  game: AE 1.7.104 with all five Feeding Perk Notification messages
  shown through `Message.Show`; SE 1.5.97 and AE 1.6.1170 (test
  instances, B612 + SkyUI added) with items registered through
  `b612_NotificationManager.Register`/`EnclosesWith` (hide, exact with
  event, before/after with event, a near miss and control lines). In a
  loaded save (AE 1.7.104) Feeding Perk Notification's werewolf and
  vampire lord announcements show with their icons and no line stays in
  the notification area. In a coc session B612's Announcement widget
  draws nothing even when called directly (SkyUI widget not set up
  there), so test it from a save. Lines Vanilla shows
  (capture off) reach B612 the normal way. Testing note: b612.esp needs
  SkyUI_SE.esp as master; injecting the SWF by hand from DevBench does
  not bind its class (no `onLoad`), use B612's own Papyrus calls.
- `HUDNotifications::Update` (vfunc 0x1) is a second net: plain
  notification entries (no quest, no word of power) are taken out of the
  queue before Vanilla shows them. In every test so far all lines came
  through the main path; the net never logged.
- Quest, skill, level and other `HUDNotifications` types keep their Vanilla
  look (they can be moved and resized, see Center notifications).
- Sounds: `HUDData` has no sound field, so a sound passed to
  `ShowHUDMessage` cannot ride the main path. Queue entries do carry one;
  the Update hook plays it before erasing the entry.
- Threads: the hooks run on the game thread, overlay and menu on the
  framework's render callback. The game thread never reads `Settings`; it
  reads `CaptureSettings`, a copy published under a lock by
  `LoadSettings`/`SaveSettings`. Entries and history share `g_lock`; the
  overlay and the history page copy them out before drawing.
- A notification that is exactly one `$Key` is translated through the
  Scaleform translator (read-only), like the Vanilla text field does
  (seen: `$Initialization_Start` from Racial Skin Variance). So is
  `$Key{argument}` (1.4.5, Whose Quest is it Anyway NG sends
  `$WHQA_Msg00{<quest name>}`, its file has `$WHQA_Msg00{}`): the
  argument may contain spaces, the key may not, and the braces must pair
  up (`Text::IsTranslationKey`; `$Nope{a}}` came out as `$Nopea}`).
  CommonLib's `SKSE::Translation::Translate` looks up `$Key{}` and fills
  in the arguments, even when the translator does not know the key and
  hands it back. So `Lookup` first asks for the key with empty arguments
  (`Text::EmptyArguments`); unknown, that comes back without braces
  (`$Nope{}` -> `$Nope`) and the line stays as sent (also for
  `$Nope{$NT_Done}` and `$Nope{a}{{}}`, found in review).
  Verified 2026-11-17 on SE 1.5.97 and AE 1.6.1170 with
  ScaleformTranslationPP 1.10 and WHQA NG 1.6 (`$Nope{a b}`, `$NT_Done`,
  `$100 gold found` checked as well), and on AE 1.7.104 in
  `E:\Modlisten\Skyrim` with the same two mods added for the run only.
- Pending lines are dropped at `kPreLoadGame` / `kNewGame`. Loading
  screens inside a session keep them: the overlay neither draws nor ages
  lines while `Loading Menu` is open or the HUD movie is hidden.

## Merge rules (src/Merge.cpp)

Both halves must arrive within `MergeWindow` (default 0.35 s; real
splits arrive 16 to 50 ms apart). Rules are checked in this order:

- **YPS**: `ypsThoughts.playthoughtchoice` and
  `YpsPiercingTicker.shownotification` split any text longer than
  LongThoughtLimit (80) at the first space at or after
  `max(30, len / 2 - 3)` (byte positions) and send
  `Substring(0, p)` / `Substring(p + 1)`. The formula alone also fits
  unrelated pairs of similar length (seen in game: SMP and RSV load lines,
  two BoS lines), so a pair merges only when the joined text is one of the
  thoughts read from `Data/SKSE/Plugins/ypsThoughts/*.json` at
  kDataLoaded (2713 with the German override; the `[nnnnn]` sound prefix
  is stripped), or when it is plain text whose first half ends
  mid-sentence and whose second half starts lowercase (the ~500 ticker
  narration lines carry actor names and are in no database). Without the
  lowercase check, load-time bursts merged wrongly in game ("Zuschauer-
  Vertreiber - Ziel hinzugefügt" + "... - Bereich hinzugefügt").
- **BoS**: Bimbos of Skyrim 1.9.1.2 never splits text itself (every
  compiled script in the instance was searched); each thought is one
  `Debug.Notification("<font color=\"#FF00FF\">...</font>")`. The rule
  merges two lines in that wrapping color when the first does not end a
  sentence, for the case that something else splits them. Reports of
  "split BoS thoughts" so far were YPS thoughts (example: thought 01680,
  "Ich brauch eine Begleitung, die meine Sachen | trägt, ...").
- **Generic** (off by default): no sentence end + lowercase continuation.
- **Repeats** (not a merge rule): a repeat stacks as "(x2)" only onto the
  newest shown line, so Enabled, Disabled, Enabled stays three lines
  instead of the oldest line reading as the current state. The engine's
  ShowHUDMessage (SE 52050 / AE 52933) also drops a line sent with
  `cancelIfAlreadyQueued` (Debug.Notification, most plugins) whose text
  hash is among the last eight of the past 5 s; Auto Nearby Quest Tracker
  lost its newest state that way. The plugin clears that table (8 x {u32
  hash, u32 ms}, checked at startup against the static-init guard right
  behind it) after each line it takes, unless stacking is off. Cleared on:
  SE 1.5.97 (table 520091, guard 520093; read from the running code in the
  SE test instance, the SE exe is encrypted on disk); the AE versions listed
  in `kRepeatFilterVersionsAE` (1.6.317 to 1.6.1179, 1.7.99, 1.7.104;
  406616, 406624). Other SE versions, VR and
  newer runtimes keep the filter.
  Trade-offs: interleaved repeats (A, B, A, B) now each get a line, and a
  script sending A, B, A within one frame still loses the second A (the
  table is cleared on the main thread after the sender recorded it; a hook
  on ShowHUDMessage forcing `cancelIfAlreadyQueued` off would close that).
  Shown and hidden lines stack separately, so a hidden spammer stays one
  entry.

## Overlay (src/Overlay.cpp)

- Drawn on `GetBackgroundDrawList()` from an SMF `HudElement`, so SMF
  windows cover it. Text parsed from the Scaleform htmlText subset
  (`<font color>`, `<br>`, entities); invalid UTF-8 is read as
  Windows-1252.
- Fonts come from the framework's ImGui atlas (default: its Futura
  Condensed, extracted from the game's own font). Font size and line
  spacing are pixels at 1080p, scaled by screen height.
- Other alphabets (1.3.0): SMF loads one extra glyph set (its settings,
  Character Glyphs) into its fonts. A line whose letters the chosen font
  lacks (`ImFont_FindGlyphNoFallback`; ASCII, punctuation U+2000-206F and
  icon runs not checked) is drawn in the first atlas font that has them
  all (the framework's default font first; a candidate needs Latin
  letters, so icon fonts never qualify). Only that line switches, so a
  German font keeps its umlauts. The language fonts must not simply be
  chosen as the main font: SMF's RU font puts Cyrillic letters on the
  Latin-1 code points (ä shows as д). A line no font fits stays as it is
  ("?") and the Display page shows a hint where to set the glyphs. The
  hint is decided per frame: set when a line fits no font, cleared when
  lines needed another font and all found one, kept otherwise (so it is
  still there after the line has faded).
- Layout editor without a gamepad path since 1.3.0: the position sliders
  were removed with the Layout page, so moving needs mouse and keyboard.
- Hidden while the HUD movie is invisible, while TM hides the menus
  (`UI::IsShowingMenus`, 1.3.2), at the main menu and during
  loading screens. With `ShowInMenus` off (default), lines wait while a
  full-screen menu is open and appear when it closes; those menus are detected by name because
  Skyrim Souls RE keeps them unpaused, so `GameIsPaused()` is false there.
  Dialogue is not on the list: lines show during conversations. With
  `ShowInMenus` on, lines keep aging in those menus although the game is
  paused there; frozen at age 0 they stayed invisible (fade-in alpha 0)
  until the menu closed. Verified in the barter menu without Skyrim Souls
  RE (AE 1.6.1170): `HudVisible` does not block there, the line shows.
  Since 1.4.7 `ShowInMenus` leaves out the `JournalMenu` (quests, stats,
  the Esc pause menu) unless `ShowOverJournal` is on, as Vanilla hides
  the lines there (player request). Verified 2026-11-25 on SE 1.5.97:
  ShowInMenus on, ShowOverJournal off: journal clear, the line shows after
  closing, inventory shows it; ShowOverJournal on: the journal shows it.
  Since 1.4.4 any other menu in `UI::menuStack` that pauses the game
  counts as well (mod menus: SKSE's `CustomMenu`, used by SkyUILib's list
  menu in Skyrim Unbound Reborn). Before, lines were drawn over such a
  menu and never aged (paused, not on the list). The stack is read in an
  SKSE UI task queued on every `MenuOpenCloseEvent` and published as an
  atomic flag; the overlay (render callback) must not walk the array
  itself while the game opens and closes menus (changed after 1.4.5;
  checked 2026-11-21 on SE 1.5.97 and AE 1.6.1170 with VerboseLog:
  "Pausing menu open"/"closed" for the main menu and for SkyUILib's list
  menu, nothing for a message box; the task runs while the game is
  paused). Left out, so they behave
  as before (lines visible and paused): the small vanilla popups and
  panels that pause, message box, tutorial and favorites (review finding:
  without the exclusion lines would vanish every time Favorites opens),
  and everything while an SMF window is open (its preview lines). Only
  the message box exclusion was seen in game; DevBench could not open
  Favorites or a tutorial, they use the same pointer check.
  A mod menu that Skyrim Souls RE unpauses is not detected; lines are
  then drawn over it but age normally. Verified on AE 1.7.104, SE 1.5.97
  and AE 1.6.1170 with SkyUILib's list menu filled through
  `UILIB_1.ListMenu_SetData`: no line over the menu, lines (also one sent
  while it was open) appear after closing and fade; message box
  unchanged. Same result on SE 1.5.97 with the menu from the report,
  Skyrim Unbound Immersive Choice (Nexus 191678), which opens its own SWF
  through `UI.OpenCustomMenu("skyrimunboundorigins")`.
- Layout editor ("Edit layout..." on the Display page): an SMF window
  (`AddWindow`) with Done replaces the main window. A yellow frame around
  the lines and a labelled box per center group (see Center
  notifications) follow a left-button drag; the mouse wheel resizes (lines:
  font size; boxes: 5 % per notch), right-click puts it back. A drag saves
  on release, the wheel half a second after the last notch, right-click at
  once. The topmost frame under the mouse takes a gesture (center boxes
  above the lines), so one notch never changes two things. Arrow keys
  move the last clicked frame one pixel (Shift: ten); the window takes no
  keyboard navigation for that. With alignment "Auto" (default,
  `AutoAlign=1`) the lines' alignment follows the block's center (left
  third left, right third right, else centered), so the block grows away
  from the nearer screen edge. Players asked for manual control back, so
  a combo (Display page and editor window) can also fix left, centered or
  right; dragging then keeps it. Switching leaves the block (the sample
  lines outside the editor) in place and only moves the anchor inside it;
  picking Auto again changes nothing. A line that would reach past a side
  edge (right-aligned close to the left edge, MaxWidth raised later) is
  drawn moved onto the screen; the saved place stays.
  The window pauses the game, so nothing
  that needs the HUD to run (a sample popup) can be shown there; an
  earlier preview button was dropped for that reason.

## Settings and strings

- `Data/SKSE/Plugins/NotificationTweaks.ini`; the dev mod ships an empty
  one so USVFS writes back into the mod instead of overwrite.
- The release zip ships no INI, so the first save creates it. Under MO2
  that lands in `overwrite\` and is read back on the next start (tested
  on AE 1.6.1170 with no INI anywhere, 1.4.0). A failed write is logged
  once with path and Windows error.
- Settings are written one whole section at a time
  (`WritePrivateProfileSectionA`, one `WriteSection` for all of them,
  [Hidden] and [Durations] included). A whole write also drops keys and
  comments a user added to those sections by hand. The first save of a
  session reads every value back and logs a warning on a mismatch; a
  match is no proof the values persist (a redirect would answer the read
  as well). #2
  (MO2 2.5.2, game in a Steam library outside the instance): every
  per-key `WritePrivateProfileStringA` was dropped with no error and no
  file, while the [Durations] section write created the INI. Not
  reproduced in the lab (same MO2 and usvfs version, game inside the
  instance); the section writes are the path that worked for the user.
- `$Key` notifications are translated through our table, then only the
  translator's virtual `Translate()`. Never read `translationMap` (or any
  translator member) directly: ScaleformTranslationPP installs its own
  translator, and that read crashed 1.0.0 on SE 1.5.97 for a key nobody
  translates.
- Translations are parsed into the plugin's own table (never
  `SKSE::Translation::ParseTranslation`, which crashed Quick Audio Sliders
  1.0.0 by writing the engine table during startup). English defaults are
  compiled in; `tools/strings.py` generates `Translation.h`, the
  `LoadStrings()` body and both UTF-16 translation files.
- History: last 100 lines with real time, memory only (save-neutral).

## Icon fonts (1.1.0)

- Oblivion Interaction Icons sets GMSTs like sQuickSaving to
  `<font face='$Iconographia'> w </font>`; the face is mapped in
  `Interface\fontconfig.txt` (`map "$Iconographia" = "Iconographia"`) to a
  DefineFont3 in `Interface\Fonticon.swf` (CWS, zlib).
- `Markup::Parse` keeps text inside a face whose name contains "icon" or
  "symbol" as runs with `iconFace` set; `Visible()` leaves them out (merge
  rules, history and hide keys see text only).
- `SwfFont` (pure, unit-tested) parses fontconfig.txt, inflates the SWF,
  reads DefineFont2/3 glyph shapes (curves flattened, EM units) and
  rasterizes them even-odd. Each shape is read only within its own slice
  of the shape table; glyph count, points per glyph and atlas height are
  capped, and loading runs in try/catch (a bad file means no icons, never
  a crash).
- `IconFont::Preload` loads every icon face fontconfig.txt maps at
  kDataLoaded (and again when "Draw icon fonts" is switched on in the
  menu after starting with it off) (about 0.3 s with OII and the vanilla `$SkyrimSymbolsFont`
  from fonts_en.swf), so nothing is read during play. Glyphs are packed
  into one white RGBA atlas (alpha = coverage) at 96, 48 and 24 px; the
  overlay samples the level closest above its line height, because the
  menu framework's sampler has no mipmaps. The D3D11 texture is created
  on the render thread on first draw; if that fails, `Has()` turns false
  and such lines go back to Vanilla. A font too large for the atlas keeps
  the most glyphs that fit at all three levels together (cutting level by
  level left it with none). Glyph boxes include outline parts
  outside the advance. The overlay draws each glyph with `AddImage`, one
  line high, tinted like text, with the same shadow/outline.
- Nothing ships from OII: the font is read from the player's install.
- A line with nothing drawable (icon fonts off via `DrawIconFonts`, or
  the font missing) makes `Capture::Push` return false and goes back to
  the Vanilla HUD, which renders the icon itself, unless it is hidden
  (then Push swallows it). It is recorded in the history either way.
- The History page draws a line's icon glyphs before its text (one text
  line high, tinted like the line); "(icon)" only appears when the glyphs
  cannot be drawn. Icon-only lines get an eye too (see Hiding).
- Verified in game (AE 1.7.104, OII DSD 2.60): 60 drawable glyphs; save
  and load icons, colored icons and icon + text render at the overlay's
  position.

## Hiding (1.1.0)

- The eye on a History line hides by key: `Text::HideKey` turns the
  visible text (`Markup::Visible`) into a key with every ASCII digit run
  replaced by `#`, so "25 Gold added" and "30 Gold added" share one key.
  A line without text is keyed by its icon glyphs instead
  (`Markup::IconKey`, e.g. `[icon] $Iconographia:w`). A hidden line stays
  hidden even when it cannot be drawn (icon fonts off or missing):
  `Capture::Push` swallows it instead of handing it to Vanilla.
- Keys live in `[Hidden]` as `Count` plus `Line1..N`, each value quoted
  (the profile API strips outer quotes, keeping edge spaces) and
  `%XX`-escaped for bytes >= 0x80, < 0x20 and `%` (the A-API goes through
  the ANSI codepage, which breaks UTF-8 on DBCS locales). The section is
  written in one `WritePrivateProfileSectionA` call outside `g_lock`.
- Hidden lines stay in the live queue (so a second half can still merge)
  but are not drawn, do not count for MaxVisible and never hold up queue
  mode. A line that is shown again (eye, "show all" or a merge that changes
  its key) restarts: `started`/`age` reset and it moves to the back as the
  newest line.
- With "Replace Vanilla notifications" off the eye is disabled; the Vanilla
  HUD shows everything then.

## Own display time (1.2.0)

- A slider at the right edge of a History row sets the fully visible time
  for every line with the same hide key (`[Durations]`: `Count`, `LineN`
  escaped like `[Hidden]`, `TimeN` in seconds within `Limits::kDuration`).
  Fade in and fade out stay general.
- It is always there (a hover-only slider is out of reach with a gamepad)
  and dimmed while the line uses the general setting and its row is not
  hovered, so lines with their own time stand out. With "Replace Vanilla
  notifications" off it is disabled, like the eye. Right-click goes back
  to the general setting. The value applies to live lines at once; the
  file is written on release (or, if the row vanished mid-edit, on the
  next History frame or when the menu closes).
- `Entry::duration` is resolved when a line arrives or merges and when a
  time changes; the overlay's alpha, lifetime and MaxVisible fade and the
  stacking window use it instead of the general Duration.

## Center notifications (1.3.0)

- Location discovered (also Dynamic Location Pop-ups, which sends a plain
  `kLocationDiscovery` HUD message, see its `Manager::SendLocationPopup`),
  quests and objectives, skill and level increases, words of power and
  dragon souls all show in `HUDMovieBaseInstance.QuestUpdateBaseInstance`
  (Vanilla and Dragonborn UI `hudmenu.swf` alike), one entry at a time from
  the `HUDNotifications` queue, whose `root` is that clip.
- `CenterNotifications` (game thread, around the `HUDNotifications::Update`
  hook): when the front entry leaves the queue it starts showing; if it is
  a center type, the clip gets that group's offset (HUD units) and scale
  via `SetDisplayInfo`, relative to the HUD's own values. Plain lines that
  Vanilla still shows (capture off, undrawable icons) never touch the clip,
  so a popup on screen is not moved. The HUD's own values are read again
  whenever the clip is no longer where it was last set (a HUD mod moved it,
  the movie reloaded). Center entries never overlap, so groups can sit in
  different places. Types are mapped through `RE::GetHUDMessageType` (VR
  shifts them by 3). `[CenterNotifications]` holds `<Group>X/Y/Scale` for
  Location, Quest, Skill, Shout (`kCenterKeys`).
- The editor's boxes come from a geometry measured about once a second
  (`localToGlobal` of the clip origin through the movie's visible frame):
  origin in screen pixels, pixels per HUD unit on each axis and the HUD's
  own clip scale. `Geometry::TitleRect` estimates the title line from
  that; in game a popup lands inside the box.
- Test hook: with `VerboseLog=1` a notification `NTDEBUG:<type>:<text>`
  with the location type (`kLocationDiscovery`, 26 on SE/AE) becomes a
  location popup, sent like DLP does; other types are refused (they would
  need a quest or word of power).

## Testing notes

- Unit tests (`tests/Tests.cpp`, built and run by `tools/build.ps1` and
  again by `package.ps1`) cover the pure code: YPS/BoS/generic merge
  rules, markup parsing, entities and icon runs, the 1252 fallback, hide
  keys, the `[Hidden]` and ImGui format escaping, UTF-8 code points, fontconfig parsing,
  the even-odd rasterizer and the atlas level choice. They link
  `Merge.cpp`, `Markup.cpp` and `SwfFont.cpp` (with zlib) against
  `tests/TestPCH.h` (no CommonLibSSE, `logs::` is a no-op). Setting
  `NT_TEST_SWF` (path to a .swf) and `NT_TEST_FONT` (font name) also loads
  a real font library and writes its "w" glyph as `glyph_w.pgm`. Hooks,
  overlay, textures and menu stay in-game tests.
- Not unit-tested: the `[Durations]` / `WriteKeySection` round trip (the
  escaping it uses is), the engine repeat-filter table and the History
  slider. Checked in game on AE 1.7.104: three fast Auto Nearby Quest
  Tracker toggles all arrive, Papyrus A, B, A, A shows "A / B / A (x2)",
  the startup log has no "Engine repeat filter left alone" line there,
  and the slider (dimmed default, own time, right-click reset, saved on
  release, kept across a restart) works by hand. In the test instances
  (`instances/` at the lab root) SE 1.5.97 and AE 1.6.1170 log "Engine
  repeat filter cleared after each taken line" and Papyrus A, B, A (1 s
  apart) arrives as three lines; ANQT itself and the menu were not run
  there.
- Center notifications, checked in game (AE 1.7.104, Dragonborn UI HUD):
  a location popup and a quest objective right after it each at their own
  place and size; boxes drag, resize and reset; values survive a restart.
- `tools/deploy.ps1 [-Register]`, then
  `..\..\tools\agent\launch-skyrim-skse.ps1` and DevBench. Most tests need
  no save: `coc riverwood` (DevBench console) from the main menu avoids
  the missing-content dialogs. Two overlapping loads (a stale load script
  plus a manual one) crashed in `Main::ReloadFormData`. Loading the save
  by name only works once the data is loaded; the test save asks about
  missing `iWant Status Bars.esp` / `SLWidgets.esp` (answer Yes, never
  save); a Bethesda.net `LoginMenu` can block the load (close it).
- Notifications are sent with a DevBench `scenario` of `papyrus` calls to
  `Debug.Notification`, so halves arrive back to back like from a script.
  `Message.Show` needs explicit float args or `fillNeutral`.
- The running game keeps `build/release/NotificationTweaks.pdb` open
  (dbghelp follows the embedded path): quit the game before linking.
- The SMF cursor follows relative raw mouse input; driving it from outside
  with absolute moves is unreliable, so drag tests are manual. Clicks on
  menu items work with Windows-MCP absolute clicks on the game monitor, but
  ImGui may register a click at the previous cursor position, so click the
  same spot twice when one seems to be missed.
