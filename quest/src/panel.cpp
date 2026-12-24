// SPDX-License-Identifier: GPL-3.0-or-later
#include "panel.hpp"

#include "colors.hpp" // made by build.py from brand/brand.py, like the colors of the PS5 page

#include <algorithm>
#include <cmath>

namespace {
constexpr Tint NIGHT = tint(COLOR_NIGHT), AREA = tint(COLOR_AREA), FIELD = tint(COLOR_FIELD), LINE = tint(COLOR_LINE);
constexpr Tint STRONG = tint(COLOR_STRONG), TEXT = tint(COLOR_TEXT), SOFT = tint(COLOR_SOFT), FAINT = tint(COLOR_FAINT);
constexpr Tint ACCENT = tint(COLOR_ACCENT), ACCENT_LIGHT = tint(COLOR_ACCENT_LIGHT), ON_ACCENT = tint(COLOR_ON_ACCENT);
constexpr Tint GOOD = tint(COLOR_GOOD), WARN = tint(COLOR_WARN), BAD = tint(COLOR_BAD);

constexpr float RAIL = 292, LEFT = 332, RIGHT = 1236, WIDE = RIGHT - LEFT, TOP = 128;

constexpr uint32_t PS = 1u << 16, CREATE = 1u << 0, OPTIONS = 1u << 3, TOUCHPAD = 1u << 20;

enum : uint32_t { // widget numbers; the same plus MOVING for a second animation of the widget
    TABS = 1, LANGUAGE = 10, CLOSE = 11, PADS = 20, SHOW = 30, STICK = 40, SIZE = 50, FAR, CURVE, CENTER, RESET,
    LEVELS = 60, HERTZ = 70, TEST = 80, BACK = 81, PROGRESS = 82, SWAPS = 100, AROUND = 110,
    FRAME = 120, POWER = 130, SHARP = 140, SMOOTH = 145, TV = 150, UPDATE = 160, MARK = 161, NUMBERS = 170, CORNER = 180, LOADING = 190, MOVING = 1000,
};

std::string meters(float value, char comma)
{
    char text[16];
    snprintf(text, sizeof(text), "%.1f m", static_cast<double>(value));
    for (char &c : text)
        if (c == '.')
            c = comma;
    return text;
}
} // namespace

float Panel::glow(uint32_t id, float target)
{
    float &value = glows_[id];
    value += (target - value) * std::min(1.0f, seconds_ * 16);
    if (std::fabs(target - value) < 0.01f)
        value = target; // settles: an equal picture is not painted again
    return value;
}

bool Panel::touch(uint32_t id, const Box &at, bool enabled)
{
    bool over = enabled && pointer_.on && at.has(pointer_.x, pointer_.y) && (!active_ || active_ == id);
    if (over)
        hovered_ = id;
    if (over && pressed_)
        active_ = id;
    return over && released_ && active_ == id;
}

bool Panel::button(uint32_t id, const Box &at, const std::string &label, bool accent, bool enabled, float size)
{
    bool clicked = touch(id, at, enabled);
    float lit = glow(id, hovered_ == id ? 1 : 0), sunk = glow(id + MOVING, active_ == id ? 1 : 0);
    Tint fill = accent ? blend(ACCENT, ACCENT_LIGHT, lit) : blend(AREA, LINE, lit);
    Tint ink = accent ? ON_ACCENT : TEXT;
    if (!enabled) {
        accent = false;
        fill = AREA.fade(0.5f);
        ink = FAINT;
    }
    Box drawn = {at.x + 3 * sunk, at.y + 3 * sunk, at.w - 6 * sunk, at.h - 6 * sunk};
    if (accent)
        ui_.box(drawn, 20, fill);
    else
        ui_.box(drawn, 20, fill, fill, blend(LINE, STRONG, lit).fade(enabled ? 1 : 0.5f), 2);
    ui_.text(at.x + at.w / 2, at.y + at.h / 2 + size * 0.36f, label, size, 620, ink, Align::Center, at.w - 28);
    return clicked;
}

int Panel::choice(uint32_t id, const Box &at, const std::vector<std::string> &options, int chosen, bool enabled)
{
    ui_.box(at, 20, FIELD, FIELD, LINE, 2);
    float each = (at.w - 12) / static_cast<float>(options.size());
    glows_.emplace(id + MOVING, static_cast<float>(chosen));
    float place = glow(id + MOVING, static_cast<float>(chosen)); // the highlight slides to the new option
    ui_.box({at.x + 6 + each * place, at.y + 6, each, at.h - 12}, 15, enabled ? TEXT : STRONG);
    int picked = -1;
    for (int i = 0; i < static_cast<int>(options.size()); i++) {
        Box one = {at.x + 6 + each * static_cast<float>(i), at.y + 6, each, at.h - 12};
        uint32_t which = id + 1 + static_cast<uint32_t>(i);
        if (touch(which, one, enabled) && i != chosen)
            picked = i;
        float lit = glow(which, hovered_ == which && i != chosen ? 1 : 0);
        if (lit > 0)
            ui_.box(one, 15, LINE.fade(lit));
        Tint ink = i == chosen ? NIGHT : enabled ? blend(SOFT, TEXT, lit) : FAINT;
        ui_.text(one.x + each / 2, one.y + one.h / 2 + 9.5f, options[static_cast<size_t>(i)], 26,
                 i == chosen ? 650 : 500, ink, Align::Center, each - 20);
    }
    return picked;
}

void Panel::slider(uint32_t id, float y, const std::string &name, const std::string &shown, float &value, float low,
                   float high, float step)
{
    Box track = {LEFT + 12, y + 62, WIDE - 24, 12};
    touch(id, {LEFT, y + 30, WIDE, 76}, true);
    if (active_ == id && pointer_.on) {
        float at = std::clamp((pointer_.x - track.x) / track.w, 0.0f, 1.0f);
        value = std::min(low + std::round(at * (high - low) / step) * step, high);
    }
    float lit = glow(id, hovered_ == id || active_ == id ? 1 : 0);
    float part = (value - low) / (high - low), knob = 19 + 4 * lit;
    ui_.text(LEFT, y + 24, name, 29, 600, TEXT);
    ui_.text(RIGHT, y + 24, shown, 29, 500, SOFT, Align::Right);
    ui_.box(track, 6, STRONG);
    ui_.box({track.x, track.y, std::max(track.w * part, 12.0f), track.h}, 6, ACCENT);
    ui_.box({track.x + track.w * part - knob, track.y + 6 - knob, 2 * knob, 2 * knob}, knob,
            blend(ACCENT, ACCENT_LIGHT, lit));
}

void Panel::row(uint32_t id, float y, const char *name, const std::vector<std::string> &options, int &chosen, float tall)
{
    ui_.text(LEFT, y + tall / 2 + 9, text_(name), 28, 600, TEXT, Align::Left, 280);
    int picked = choice(id, {LEFT + 300, y, WIDE - 300, tall}, options, chosen);
    if (picked >= 0)
        chosen = picked;
}

std::string Panel::phrase(const std::string &key, const std::string &value) const
{
    std::string out = text_(key);
    size_t at = out.find("{v}");
    return at == std::string::npos ? out : out.replace(at, 3, value);
}

// The PS5 gets the new version first; the app then takes from it the one that goes with it.
Panel::Offer Panel::offer(const PanelView &view)
{
    auto known = [&](const char *key) {
        auto found = view.summary.find(key);
        return found == view.summary.end() ? std::string() : found->second;
    };
    std::string ps5 = known("version");
    return ps5.empty() ? Offer::None : newer(known("latest"), ps5) ? Offer::Ps5
           : newer(ps5, OTHERVISOR_VERSION) ? Offer::App : Offer::None;
}

void Panel::version(const PanelView &view, float y)
{
    auto known = [&](const char *key) {
        auto found = view.summary.find(key);
        return found == view.summary.end() ? std::string() : found->second;
    };
    std::string ps5 = known("version"), state = known("update"), error = known("update_error");
    std::string words = "App " OTHERVISOR_VERSION + (ps5.empty() ? "" : "  ·  PS5 " + ps5);
    bool busy = view.update_busy || state == "downloading" || state == "installing";
    Offer what = offer(view);
    if (*view.update)
        words = text_(view.update);
    else if (busy)
        words = text_("p.update_busy");
    else if (what != Offer::None && !error.empty())
        words = text_(error == "game" ? "update.error.game" : "p.update_failed");
    ui_.text(LEFT, y, text_("p.version"), 27, 600, TEXT, Align::Left, 300);
    if (what == Offer::None) {
        ui_.text(RIGHT, y, words, 27, 480, SOFT, Align::Right, WIDE - 320);
        return;
    }
    ui_.text(RIGHT - 296, y, words, 27, 480, SOFT, Align::Right, WIDE - 296 - 180);
    if (button(UPDATE, {RIGHT - 276, y - 37, 276, 56}, text_(what == Offer::Ps5 ? "p.update_ps5" : "p.update_app"), true,
               !busy, 25))
        (what == Offer::Ps5 ? ask_.update_ps5 : ask_.update_app) = true;
}

void Panel::rail(bool notice)
{
    // The logo, as in brand/logo.svg: a visor with the sun in the gap for the nose.
    constexpr float UNIT = 60 / 64.0f;
    ui_.box({40, 40, 60, 60}, 15 * UNIT, NIGHT);
    ui_.box({40 + 9 * UNIT, 40 + 19 * UNIT, 46 * UNIT, 26 * UNIT}, 9 * UNIT, TEXT);
    ui_.box({40 + 19.5f * UNIT, 40 + 36.6f * UNIT, 25 * UNIT, 25 * UNIT}, 12.5f * UNIT, NIGHT);
    ui_.box({40 + 24.5f * UNIT, 40 + 41 * UNIT, 15 * UNIT, 15 * UNIT}, 7.5f * UNIT, tint(0xffb07f), tint(0xf1784a));
    ui_.text(112, 81, "Othervisor", 30, 720, TEXT, Align::Left, RAIL - 120);
    static const struct {
        Icon icon;
        const char *text;
    } PAGES[] = {{Icon::Pad, "p.ps5"}, {Icon::Screen, "p.screen"}, {Icon::Picture, "p.picture"}, {Icon::Wifi, "p.connection"},
                 {Icon::Hand, "p.controllers"}, {Icon::Chart, "p.numbers"}};
    float place = glow(TABS + MOVING, static_cast<float>(tab_));
    ui_.box({24, TOP + 84 * place, RAIL - 48, 72}, 20, ACCENT.fade(0.16f));
    ui_.box({24, TOP + 84 * place + 20, 5, 32}, 2.5f, ACCENT);
    for (int i = 0; i < static_cast<int>(std::size(PAGES)); i++) {
        uint32_t id = TABS + static_cast<uint32_t>(i);
        Box at = {24, TOP + 84 * static_cast<float>(i), RAIL - 48, 72};
        if (touch(id, at, true)) {
            tab_ = i;
            test_page_ = false;
        }
        float lit = glow(id, hovered_ == id && i != tab_ ? 1 : 0);
        if (lit > 0)
            ui_.box(at, 20, LINE.fade(0.6f * lit));
        Tint ink = i == tab_ ? TEXT : blend(SOFT, TEXT, lit);
        ui_.icon(PAGES[i].icon, 68, at.y + 36, 38, i == tab_ ? ACCENT : ink);
        ui_.text(104, at.y + 46, text_(PAGES[i].text), 28, i == tab_ ? 650 : 520, ink, Align::Left, RAIL - 140);
        if (notice && PAGES[i].icon == Icon::Wifi)
            ui_.box({RAIL - 48, at.y + 14, 12, 12}, 6, ACCENT);
    }
    static const char *const CODES[] = {"", "en", "pt-BR", "es"};
    Box at = {24, HEIGHT - 100, RAIL - 48, 64};
    if (touch(LANGUAGE, at, true)) {
        size_t now = 0;
        while (now < std::size(CODES) - 1 && settings_.language != CODES[now])
            now++;
        settings_.language = CODES[(now + 1) % std::size(CODES)];
    }
    float lit = glow(LANGUAGE, hovered_ == LANGUAGE ? 1 : 0);
    ui_.box(at, 18, LINE.fade(0.6f * lit));
    ui_.icon(Icon::Globe, 68, at.y + 32, 32, blend(SOFT, TEXT, lit));
    ui_.text(104, at.y + 41, text_(settings_.language.empty() ? "p.automatic" : "_name"), 25, 500,
             blend(SOFT, TEXT, lit), Align::Left, RAIL - 140);
}

void Panel::page_ps5(const PanelView &view)
{
    auto known = [&](const char *key) {
        auto found = view.summary.find(key);
        return found == view.summary.end() ? std::string() : found->second;
    };
    bool in_vr = known("vr") == "1" || view.game_video;
    std::string game = known("game");
    std::string state = !view.linked ? text_("p.no_ps5")
                        : in_vr ? phrase("p.in_vr", game.empty() ? text_("p.a_game") : game) : text_("p.on_screen");
    ui_.box({LEFT, TOP + 3, 14, 14}, 7, view.linked ? GOOD : WARN);
    ui_.text(LEFT + 28, TOP + 20, state, 27, 480, SOFT, Align::Left, WIDE - 28);

    static const struct {
        const char *text;
        uint32_t bit;
    } KEYS[] = {{"PS", PS}, {"Create", CREATE}, {"Touchpad", TOUCHPAD}, {"Options", OPTIONS}};
    float each = (WIDE - 3 * 16) / 4;
    for (int i = 0; i < 4; i++) {
        uint32_t id = PADS + static_cast<uint32_t>(i);
        button(id, {LEFT + (each + 16) * static_cast<float>(i), TOP + 48, each, 88}, KEYS[i].text, !i,
               !view.ps5.empty(), 30);
        if (active_ == id && pointer_.down)
            ask_.buttons |= KEYS[i].bit;
    }
    ui_.text(LEFT, TOP + 172, text_("p.hold"), 24, 450, SOFT, Align::Left, WIDE);

    ui_.text(LEFT, TOP + 238, text_("p.show"), 28, 600, in_vr ? TEXT : FAINT, Align::Left, 330);
    ask_.screen = choice(SHOW, {LEFT + 350, TOP + 200, WIDE - 350, 64}, {text_("p.show_auto"), text_("p.show_screen")},
                         view.screen_asked && in_vr, in_vr);
    ui_.text(LEFT, TOP + 318, text_("p.stick"), 28, 600, TEXT, Align::Left, 330);
    int stick = choice(STICK, {LEFT + 350, TOP + 280, WIDE - 350, 64},
                       {text_("p.stick_normal"), text_("p.stick_dpad")}, settings_.left_dpad);
    if (stick >= 0)
        settings_.left_dpad = stick;

    // Which button is which.
    struct Row {
        std::string name;
        Icon icon;
        std::string to;
    };
    std::string trigger = text_("p.trigger"), click = text_("p.click");
    bool ab = settings_.swap_ab, grip = settings_.swap_grip, sticks = settings_.swap_sticks;
    const std::vector<Row> rows[2] = {
        {{"X", Icon::Square, ""}, {"Y", Icon::Triangle, ""}, {"Grip", Icon::Count, grip ? "L2" : "L1"},
         {trigger, Icon::Count, grip ? "L1" : "L2"}, {click, Icon::Count, sticks ? "R3" : "L3"},
         {"Menu", Icon::Count, "Options"}},
        {{"A", ab ? Icon::Circle : Icon::Cross, ""}, {"B", ab ? Icon::Cross : Icon::Circle, ""},
         {"Grip", Icon::Count, grip ? "R2" : "R1"}, {trigger, Icon::Count, grip ? "R1" : "R2"},
         {click, Icon::Count, sticks ? "L3" : "R3"}, {text_("p.menu_dpad"), Icon::Count, text_("p.dpad")}}};
    float top = TOP + 376, wide = (WIDE - 20) / 2;
    for (int hand = 0; hand < 2; hand++) {
        float x = LEFT + (wide + 20) * static_cast<float>(hand);
        ui_.box({x, top, wide, 262}, 24, FIELD);
        ui_.text(x + 26, top + 46, text_(hand ? "p.right_hand" : "p.left_hand"), 24, 620, SOFT);
        for (size_t i = 0; i < rows[hand].size(); i++) {
            const Row &row = rows[hand][i];
            float column = i % 2 ? 176.0f : 0.0f; // the second one needs more room
            float room = i % 2 ? wide - 176 - 44 : 156;
            float cx = x + 26 + column, cy = top + 104 + 60 * static_cast<float>(i / 2);
            float to = row.icon != Icon::Count ? 28 : ui_.measure(row.to, 25, 650);
            float w = ui_.text(cx, cy, row.name, 25, 480, TEXT, Align::Left, room - to - 14);
            if (row.icon != Icon::Count)
                ui_.icon(row.icon, cx + w + 28, cy - 9, 28, ACCENT);
            else
                ui_.text(cx + w + 14, cy, row.to, 25, 650, ACCENT);
        }
    }
}

void Panel::page_screen()
{
    char comma = text_("p.comma")[0];
    slider(SIZE, TOP - 8, text_("p.size"), meters(settings_.width, comma), settings_.width, Settings::MIN_WIDTH,
           Settings::MAX_WIDTH, 0.1f);
    slider(FAR, TOP + 92, text_("p.distance"), meters(settings_.distance, comma), settings_.distance,
           Settings::MIN_DISTANCE, Settings::MAX_DISTANCE, 0.1f);
    long percent = std::lround(settings_.curve * 100);
    slider(CURVE, TOP + 192, text_("p.curve"), percent ? std::to_string(percent) + "%" : text_("p.flat"),
           settings_.curve, 0, 1, 0.05f);
    float each = (WIDE - 20) / 2;
    if (button(CENTER, {LEFT, TOP + 304, each, 72}, text_("p.recenter"), true))
        ask_.recenter = true;
    if (button(RESET, {LEFT + each + 20, TOP + 304, each, 72}, text_("p.default"), false)) {
        Settings fresh;
        settings_.width = fresh.width;
        settings_.distance = fresh.distance;
        settings_.curve = fresh.curve;
    }
    // Five names: the options start on the line below their title.
    ui_.text(LEFT, TOP + 426, text_("p.around"), 28, 600, TEXT, Align::Left, WIDE);
    int around = choice(AROUND, {LEFT, TOP + 442, WIDE, 58},
                        {text_("p.around.0"), text_("p.around.1"), text_("p.around.2"), text_("p.around.3"),
                         text_("p.around.4")}, settings_.around);
    if (around >= 0)
        settings_.around = around;
    row(FRAME, TOP + 514, "p.frame", {text_("p.frame.0"), text_("p.frame.1"), text_("p.frame.2")}, settings_.frame);
    ui_.paragraph(LEFT, TOP + 606, WIDE, text_("p.screen_help"), 23, 450, SOFT);
}

void Panel::menu_mark(float x, float y, float size, const Tint &color)
{
    for (int line = -1; line <= 1; line++)
        ui_.box({x - size / 2, y - size * 0.08f + size * 0.34f * static_cast<float>(line), size, size * 0.16f}, size * 0.08f, color);
}

// The two controllers seen from the front, and what each part is on the PS5 with the swaps chosen.
void Panel::controllers(float left, float top, float s)
{
    const Tint body = tint(0x1d3a45), part = tint(0x33525d), wire = SOFT.fade(0.55f);
    for (int hand = 0; hand < 2; hand++) {
        // x counts from the outer side of each hand: the right one is the mirror of the left one.
        auto place = [&](float x, float y, float w, float h) {
            return Box{left + (hand ? 904 - x - w : x) * s, top + y * s, w * s, h * s};
        };
        auto disc = [&](float x, float y, float size, const Tint &fill, const Tint &edge, float line) {
            ui_.box(place(x - size / 2, y - size / 2, size, size), size * s / 2, fill, fill, edge, line * s);
        };
        auto line = [&](float from, float to, float y) { // with a dot on the controller's end, at from
            ui_.box(place(std::min(from, to), y - 1, std::fabs(to - from), 2), 0, wire);
            disc(from, y, 8, SOFT, {}, 0);
        };
        auto label = [&](bool outer, float y, const std::string &words, float size, int weight, const Tint &ink, float room) {
            float x = outer ? 172.0f : 384.0f; // the end that touches the line
            ui_.text(left + (hand ? 904 - x : x) * s, top + y * s, words, size * s, weight, ink,
                     outer != static_cast<bool>(hand) ? Align::Right : Align::Left, room * s);
        };
        const char *side = hand ? "R" : "L", *stick_side = (hand != 0) != (settings_.swap_sticks != 0) ? "R" : "L";
        bool grip = settings_.swap_grip;

        ui_.box(place(239, 126, 62, 112), 28 * s, body, tint(0x142c35), STRONG, 2 * s);
        ui_.box(place(294, 164, 15, 46), 7 * s, part, part, SOFT, 1.5f * s); // grip
        disc(270, 96, 168, {}, STRONG, 7);
        disc(270, 96, 122, body, STRONG, 2);
        ui_.box(place(238, 2, 64, 32), 13 * s, part, part, SOFT, 1.5f * s); // trigger
        disc(243, 92, 48, part, SOFT, 1.5f);                               // stick
        disc(243, 92, 28, body, {}, 0);

        line(246, 180, 18);
        label(true, 20, side + std::string(grip ? "1" : "2"), 25, 680, ACCENT, 170);
        label(true, 42, text_("p.trigger"), 19, 480, SOFT, 170);
        line(243, 180, 92);
        label(true, 92, text_("p.stick_normal") + " " + stick_side, 25, 680, ACCENT, 170);
        label(true, 114, text_("p.click") + ": " + stick_side + "3", 19, 480, SOFT, 170);

        static const struct {
            const char *name;
            Icon icon, swapped;
            float x, y;
        } KEYS[2][2] = {{{"Y", Icon::Triangle, Icon::Triangle, 301, 68}, {"X", Icon::Square, Icon::Square, 298, 110}},
                        {{"B", Icon::Circle, Icon::Cross, 301, 68}, {"A", Icon::Cross, Icon::Circle, 298, 110}}};
        for (const auto &key : KEYS[hand]) {
            line(key.x + 16, 378, key.y);
            disc(key.x, key.y, 34, part, SOFT, 1.5f);
            Box at = place(key.x, key.y, 0, 0), end = place(400, key.y, 0, 0);
            ui_.text(at.x, at.y + 7 * s, key.name, 20 * s, 650, TEXT, Align::Center);
            ui_.icon(settings_.swap_ab ? key.swapped : key.icon, end.x, end.y, 26 * s, ACCENT);
        }
        disc(264, 140, 24, part, hand ? STRONG : SOFT, 1.5f);
        if (!hand) { // on the right it belongs to the headset
            line(276, 378, 140);
            Box at = place(264, 140, 0, 0);
            menu_mark(at.x, at.y, 12 * s, TEXT);
            label(false, 148, "Options", 23, 680, ACCENT, 130);
        }
        line(309, 378, 187);
        label(false, 189, side + std::string(grip ? "2" : "1"), 25, 680, ACCENT, 64);
        label(false, 211, "Grip", 19, 480, SOFT, 64);
    }
}

// What the menu button does alone and together with the others, in two columns, and what opens the panel.
void Panel::combinations(float left, float top, float wide, float height, float size)
{
    const std::pair<std::string, std::string> all[] = {
        {text_("p.menu.press"), "Options"},
        {text_("p.menu.hold"), text_("p.menu.options")},
        {"+ " + text_("p.menu.left_trigger"), "Create"},
        {"+ " + text_("p.menu.right_stick"), text_("p.dpad")},
        {"+ A", "Touchpad"},
        {"+ B", "PS"}};
    float last = top + height * 3.5f + size * 0.34f;
    ui_.text(left + wide, last, text_("p.menu.panel"), size, 650, ACCENT, Align::Right, wide * 0.3f);
    ui_.text(left, last, text_("p.menu.together"), size, 480, TEXT, Align::Left, wide * 0.68f);
    float column = (wide - 40) / 2;
    for (size_t i = 0; i < std::size(all); i++) {
        float x = left + (i % 2 ? column + 40 : 0), y = top + height * static_cast<float>(i / 2);
        menu_mark(x + size * 0.5f, y + height * 0.5f - size * 0.02f, size * 0.85f, SOFT);
        float base = y + height * 0.5f + size * 0.34f;
        float to = ui_.text(x + column, base, all[i].second, size, 650, ACCENT, Align::Right, column * 0.5f);
        ui_.text(x + size * 1.4f, base, all[i].first, size, 480, TEXT, Align::Left, column - to - size * 1.4f - 14);
        ui_.box({x, y + height - 1, column, 1.5f}, 0, LINE.fade(0.8f));
    }
}

void Panel::page_controls()
{
    controllers(LEFT, TOP - 14, 1);
    combinations(LEFT, TOP + 238, WIDE, 40, 23);
    ui_.text(LEFT, TOP + 470, text_("p.swap"), 28, 600, TEXT, Align::Left, WIDE);
    const std::pair<const char *, int *> swaps[] = {{"p.swap.ab", &settings_.swap_ab},
                                                    {"p.swap.trigger", &settings_.swap_grip},
                                                    {"p.swap.sticks", &settings_.swap_sticks}};
    float each = (WIDE - 32) / 3;
    for (int i = 0; i < 3; i++)
        if (button(SWAPS + static_cast<uint32_t>(i), {LEFT + (each + 16) * static_cast<float>(i), TOP + 494, each, 68},
                   text_(swaps[i].first), *swaps[i].second, true, 25))
            *swaps[i].second = !*swaps[i].second;
}

// Shown once, by itself, with the first picture.
void Panel::draw_guide()
{
    ui_.text(WIDTH / 2.0f, 82, text_("p.guide"), 42, 700, TEXT, Align::Center, WIDTH - 120);
    controllers((WIDTH - 904 * 1.3f) / 2, 126, 1.3f);
    combinations(80, 466, WIDTH - 160, 56, 27);
    ui_.text(WIDTH / 2.0f, 744, text_("p.guide_end"), 27, 560, ACCENT_LIGHT, Align::Center, WIDTH - 120);
}

void Panel::page_picture(const PanelView &view)
{
    static const struct {
        const char *name, *size;
    } LEVEL[] = {{"economy", "1080p"}, {"recommended", "1440p"}, {"maximum", "4K"}};
    auto found = view.summary.find("level");
    bool ready = found != view.summary.end();
    std::string level = ready ? found->second : "";
    if (level == level_asked_ || clock_ > level_until_)
        level_asked_.clear();
    if (!level_asked_.empty())
        level = level_asked_; // answers at once; the PS5 confirms a moment later
    float each = (WIDE - 32) / 3;
    for (int i = 0; i < 3; i++) {
        uint32_t id = LEVELS + static_cast<uint32_t>(i);
        Box at = {LEFT + (each + 16) * static_cast<float>(i), TOP - 8, each, 196};
        bool chosen = level == LEVEL[i].name;
        if (touch(id, at, ready) && !chosen) {
            ask_.level = level_asked_ = LEVEL[i].name;
            level_until_ = clock_ + 4;
        }
        float lit = glow(id, hovered_ == id ? 1 : 0), on = glow(id + MOVING, chosen ? 1 : 0);
        Tint fill = blend(blend(FIELD, AREA, lit), tint(0x3a2a26), on);
        std::string name = std::string("level.") + LEVEL[i].name;
        ui_.box(at, 24, fill, blend(fill, NIGHT, 0.35f), blend(blend(LINE, STRONG, lit), ACCENT, on), 2 + on);
        float x = at.x + 26;
        ui_.text(x, at.y + 53, LEVEL[i].size, 44, 700, ready ? TEXT : FAINT);
        ui_.text(x, at.y + 91, text_(name), 28, 650, ready ? blend(TEXT, ACCENT_LIGHT, on) : FAINT, Align::Left, each - 48);
        ui_.paragraph(x, at.y + 123, each - 48, text_(name + "_d"), 22, 450, SOFT);
        if (on > 0) {
            ui_.box({at.x + each - 58, at.y + 24, 34, 34}, 17, ACCENT.fade(on));
            ui_.icon(Icon::Good, at.x + each - 41, at.y + 41, 24, ON_ACCENT.fade(on));
        }
    }
    ui_.paragraph(LEFT, TOP + 224, WIDE,
                  text_(!ready ? "p.level_no_ps5" : level == "custom" ? "p.level_custom" : "p.level_help"),
                  23, 450, SOFT);

    // The game makes 60 frames: only the rates that show each one for the same time.
    std::vector<int> rates = {0};
    for (uint16_t rate : view.facts.rates)
        if (rate % 60 == 0)
            rates.push_back(rate);
    std::vector<std::string> names;
    int chosen = 0;
    for (size_t i = 0; i < rates.size(); i++) {
        names.push_back(i ? std::to_string(rates[i]) + " Hz" : text_("p.automatic"));
        if (rates[i] == settings_.hz)
            chosen = static_cast<int>(i);
    }
    int before = chosen;
    constexpr float ROWS = TOP + 266, EACH = 56, TALL = 52;
    row(HERTZ, ROWS, "p.hz", names, chosen, TALL);
    if (chosen != before)
        settings_.hz = rates[static_cast<size_t>(chosen)];
    row(POWER, ROWS + EACH, "p.performance", {text_("p.automatic"), text_("p.performance.1"), text_("p.performance.2")}, settings_.power, TALL);
    row(SMOOTH, ROWS + 2 * EACH, "p.smooth", {text_("p.smooth.0"), text_("p.smooth.1")}, settings_.smooth, TALL);
    row(SHARP, ROWS + 3 * EACH, "p.sharp", {text_("p.sharp.0"), text_("p.sharp.1"), text_("p.sharp.2")}, settings_.sharp, TALL);
    row(TV, ROWS + 4 * EACH, "p.tv", {text_("p.tv.0"), text_("p.tv.1"), text_("p.tv.2"), text_("p.tv.3")}, settings_.tv, TALL);
    row(LOADING, ROWS + 5 * EACH, "p.loading", {text_("p.loading.0"), text_("p.loading.1"), text_("p.loading.2")}, settings_.loading, TALL);
    // What the option under the pointer does.
    static const struct {
        uint32_t id;
        const char *text;
    } HELP[] = {{HERTZ, "p.hz_help"}, {POWER, "p.performance_d"}, {SMOOTH, "p.smooth_d"}, {SHARP, "p.sharp_d"}, {TV, "p.tv_d"},
                {LOADING, "p.loading_d"}};
    const char *help = nullptr;
    for (const auto &one : HELP)
        if (hovered_ > one.id && hovered_ < one.id + 5)
            help = one.text;
    std::string now = view.rate ? " " + phrase("p.hz_now", std::to_string(view.rate)) : "";
    ui_.paragraph(LEFT, TOP + 626, WIDE, help ? text_(help) : text_(view.cooling ? "p.hot" : "p.point") + now, 23, 450,
                  view.cooling && !help ? WARN : SOFT);
}

void Panel::page_connection(const PanelView &view)
{
    ui_.box({LEFT, TOP, WIDE, 176}, 26, tint(0x2a2f33), tint(0x4a332c), ACCENT.fade(0.35f), 2);
    ui_.text(LEFT + 32, TOP + 58, text_("p.test_title"), 32, 680, TEXT, Align::Left, WIDE - 390);
    ui_.paragraph(LEFT + 32, TOP + 98, WIDE - 390, text_("p.test_d"), 24, 450, tint(0xd8dfe0));
    if (button(TEST, {RIGHT - 316, TOP + 44, 284, 88}, text_("p.test"), true)) {
        ask_.test = true;
        test_page_ = true;
    }
    const Traffic &t = view.traffic;
    char delay[24] = "-", rate[24] = "-", frames[16] = "-", lost[16] = "-";
    // Packets in the half second the numbers are about; averaged over some 3 s, or the advice would flicker.
    float sent = static_cast<float>(t.kbits) / 2 * 1000 / 8 / AVR_CHUNK, gone = static_cast<float>(t.lost_packets);
    float follow = std::min(1.0f, seconds_ / 3);
    loss_ += ((view.linked && gone > 0 ? gone / (sent + gone) : 0) - loss_) * follow;
    frames_ += ((view.linked ? static_cast<float>(t.frames) : 60) - frames_) * follow;
    if (view.linked) {
        snprintf(frames, sizeof(frames), "%u", t.frames);
        snprintf(delay, sizeof(delay), "%u ms", (view.latency_us + 500) / 1000);
        snprintf(rate, sizeof(rate), "%u Mbit/s", (t.kbits + 500) / 1000);
        snprintf(lost, sizeof(lost), "%.1f%%", static_cast<double>(loss_ * 100));
        std::replace(lost, lost + sizeof(lost), '.', text_("p.comma")[0]);
    }
    bool network = loss_ > 0.01f, slow = view.game_video && frames_ < 45;
    const std::pair<const char *, const char *> tiles[] = {
        {"p.frames", frames}, {"p.delay", delay}, {"p.rate", rate}, {"p.lost", lost}};
    float each = (WIDE - 3 * 16) / 4;
    for (int i = 0; i < 4; i++) {
        float x = LEFT + (each + 16) * static_cast<float>(i);
        ui_.box({x, TOP + 200, each, 132}, 22, FIELD);
        ui_.text(x + 24, TOP + 246, text_(tiles[i].first), 23, 500, SOFT, Align::Left, each - 40);
        ui_.text(x + 24, TOP + 298, tiles[i].second, 34, 650, (i == 3 && network) || (i == 0 && slow) ? WARN : TEXT,
                 Align::Left, each - 40);
    }
    if (view.linked) {
        const char *health = network ? "health.network" : view.loading ? "health.loading" : slow ? "health.game" : "health.good";
        ui_.text(LEFT, TOP + 372, text_(health), 24, 560, network || slow || view.loading ? WARN : GOOD, Align::Left, WIDE);
    }
    float y = TOP + 430;
    auto line = [&](const std::string &name, const std::string &value) {
        ui_.text(LEFT, y, name, 27, 600, TEXT, Align::Left, 300);
        ui_.text(RIGHT, y, value, 27, 480, SOFT, Align::Right, WIDE - 320);
        ui_.box({LEFT, y + 24, WIDE, 2}, 0, LINE);
        y += 68;
    };
    const DeviceFacts &facts = view.facts;
    std::string wifi = text_("p.no_wifi");
    if (facts.wifi)
        wifi = "Wi-Fi " + std::string(facts.megahertz >= 5925 ? "6" : facts.megahertz >= 4900 ? "5" : "2.4") +
               " GHz, " + std::to_string(facts.signal) + " dBm";
    line(text_("p.path"), text_("p.automatic") + "  ·  " + wifi);
    line("PS5", view.ps5.empty() ? text_("p.none") : view.linked ? view.ps5 : view.ps5 + "  ·  " + text_("p.silent"));
    if (facts.battery >= 0)
        line(text_("p.battery"),
             std::to_string(facts.battery) + "%" + (facts.charging ? "  ·  " + text_("p.charging") : ""));
    version(view, y);
}

// The numbers over the game, and the button for when something odd happens.
void Panel::page_numbers(const PanelView &view)
{
    row(NUMBERS, TOP - 4, "p.numbers.show", {text_("p.numbers.0"), text_("p.numbers.1"), text_("p.numbers.2")}, settings_.numbers);
    ui_.paragraph(LEFT, TOP + 96, WIDE, text_("p.numbers_d." + std::to_string(settings_.numbers)), 24, 450, SOFT);
    ui_.text(LEFT, TOP + 210, text_("p.corner"), 28, 600, settings_.numbers ? TEXT : FAINT, Align::Left, 280);
    int corner = choice(CORNER, {LEFT, TOP + 230, WIDE, 58},
                        {text_("p.corner.0"), text_("p.corner.1"), text_("p.corner.2"), text_("p.corner.3"), text_("p.corner.4")},
                        settings_.corner, settings_.numbers != 0);
    if (corner >= 0)
        settings_.corner = corner;
    ui_.box({LEFT, TOP + 340, WIDE, 226}, 26, tint(0x2a2f33), tint(0x4a332c), ACCENT.fade(0.35f), 2);
    ui_.text(LEFT + 32, TOP + 394, text_("p.mark_title"), 32, 680, TEXT, Align::Left, WIDE - 64);
    ui_.paragraph(LEFT + 32, TOP + 434, WIDE - 390, text_("p.mark_d"), 24, 450, tint(0xd8dfe0));
    if (button(MARK, {RIGHT - 316, TOP + 424, 284, 88}, text_(view.marked ? "p.marked" : "p.mark"), true,
               view.linked && !view.marked))
        ask_.mark = true;
}

void Panel::page_test(const PanelView &view)
{
    float y = TOP + 6;
    if (view.testing) {
        ui_.text(LEFT, y + 16, text_("p.testing"), 26, 480, SOFT, Align::Left, WIDE);
        ui_.box({LEFT, y + 40, WIDE, 12}, 6, LINE);
        ui_.box({LEFT, y + 40, std::max(12.0f, WIDE * glow(PROGRESS, view.progress)), 12}, 6, ACCENT);
    } else {
        int worst = 0;
        for (const Check &check : view.checks)
            worst = std::max(worst, static_cast<int>(check.state));
        static const char *const ENDS[] = {"test.end_good", "test.end_warn", "test.end_bad"};
        const Tint inks[] = {GOOD, WARN, BAD};
        glows_[PROGRESS] = 0;
        ui_.text(LEFT, y + 34, text_(ENDS[worst]), 32, 660, inks[worst], Align::Left, WIDE);
    }
    y += 100;
    // Problems first, with what to do. What is fine shares lines, so that everything fits.
    for (int pass = 2; pass >= 1; pass--)
        for (const Check &check : view.checks) {
            if (static_cast<int>(check.state) != pass || y > HEIGHT - 260)
                continue;
            std::string key = "test." + check.key + (pass == 2 ? ".bad" : ".warn");
            Tint ink = pass == 2 ? BAD : WARN;
            ui_.box({LEFT, y - 4, 44, 44}, 22, ink.fade(0.18f));
            ui_.icon(Icon::Warn, LEFT + 22, y + 18, 28, ink);
            ui_.text(LEFT + 64, y + 26, phrase(key, check.value), 27, 620, TEXT, Align::Left, WIDE - 64);
            y = ui_.paragraph(LEFT + 64, y + 62, WIDE - 64, text_(key + "_d"), 24, 450, SOFT) + 6;
        }
    int column = 0;
    for (const Check &check : view.checks) {
        if (check.state != Check::State::Good || y > HEIGHT - 180)
            continue;
        std::string value = check.key == "setting" ? text_("level." + check.value) : check.value;
        float x = LEFT + static_cast<float>(column) * (WIDE / 2 + 8);
        ui_.icon(Icon::Good, x + 18, y + 14, 30, GOOD);
        ui_.text(x + 48, y + 23, phrase("test." + check.key + ".good", value), 25, 480, TEXT, Align::Left, WIDE / 2 - 66);
        column = !column;
        y += column ? 0 : 54;
    }
    if (!view.testing) {
        float each = (WIDE - 20) / 2;
        if (button(BACK, {LEFT, HEIGHT - 124, each, 80}, text_("p.done"), true))
            test_page_ = false;
        if (button(TEST, {LEFT + each + 20, HEIGHT - 124, each, 80}, text_("p.test_again"), false))
            ask_.test = true;
    }
}

PanelAsk Panel::draw(const PanelView &view, const PanelPointer &pointer, float seconds)
{
    pointer_ = pointer;
    seconds_ = std::min(seconds, 0.1f);
    clock_ += seconds_;
    pressed_ = pointer.down && !was_down_;
    released_ = !pointer.down && was_down_;
    was_down_ = pointer.down;
    uint32_t before = hovered_;
    hovered_ = 0;
    ask_ = {};
    ui_.begin();
    ui_.box({0, 0, WIDTH, HEIGHT}, 44, tint(0x12272f), tint(0x0b1a20), STRONG.fade(0.8f), 2);
    if (guide_) {
        draw_guide();
        return ask_;
    }
    ui_.box({RAIL, 40, 2, HEIGHT - 80}, 0, LINE.fade(0.7f));
    rail(offer(view) != Offer::None);
    static const char *const TITLES[] = {"p.ps5_title", "p.screen_title", "p.picture_title", "p.connection_title",
                                         "p.controllers_title", "p.numbers_title"};
    ui_.text(LEFT, 86, text_(test_page_ ? "p.test_title" : TITLES[tab_]), 42, 700, TEXT, Align::Left, WIDE - 90);
    Box close = {RIGHT - 60, 40, 60, 60};
    if (touch(CLOSE, close, true))
        ask_.close = true;
    float lit = glow(CLOSE, hovered_ == CLOSE ? 1 : 0);
    ui_.box(close, 30, blend(AREA, LINE, lit));
    ui_.icon(Icon::Close, close.x + 30, close.y + 30, 34, blend(SOFT, TEXT, lit));
    if (test_page_)
        page_test(view);
    else if (tab_ == 0)
        page_ps5(view);
    else if (tab_ == 1)
        page_screen();
    else if (tab_ == 2)
        page_picture(view);
    else if (tab_ == 3)
        page_connection(view);
    else if (tab_ == 4)
        page_controls();
    else
        page_numbers(view);
    if (pointer_.on) {
        float size = pointer_.down ? 9 : 12;
        ui_.box({pointer_.x - size - 3, pointer_.y - size - 3, 2 * size + 6, 2 * size + 6}, size + 3, NIGHT.fade(0.55f));
        ui_.box({pointer_.x - size, pointer_.y - size, 2 * size, 2 * size}, size, pointer_.down ? ACCENT : TEXT);
    }
    ask_.tick = (hovered_ && hovered_ != before) || (pressed_ && active_);
    if (!pointer.down)
        active_ = 0;
    return ask_;
}

int draw_numbers(Ui &ui, const NumbersView &view, const std::function<std::string(const std::string &)> &text)
{
    const Numbers::Now &n = view.now;
    const Tint warn = tint(COLOR_WARN);
    const float right = NUMBERS_WIDTH - 18;
    int rows = 0, tall = (view.all ? NUMBERS_ROWS : 3) * NUMBERS_ROW + 2 * NUMBERS_EDGE;
    ui.begin();
    ui.box({0, 0, NUMBERS_WIDTH, static_cast<float>(tall)}, 18, tint(COLOR_NIGHT, 0.72f));
    auto next = [&] { return static_cast<float>(NUMBERS_EDGE + NUMBERS_ROW * rows++) + 24; };
    auto row = [&](const char *name, const std::string &value, bool bad) {
        float y = next(), wide = ui.digits(right, y, value, 24, 650, bad ? warn : TEXT);
        ui.text(18, y, text(name), 22, 500, SOFT, Align::Left, right - 30 - wide);
    };
    row("n.fps", std::to_string(n.fps), view.game && n.fps < 45);
    if (view.all) {
        row("n.hz", std::to_string(n.hz) + " Hz", false);
        row("n.extra", std::to_string(n.extra), false);
        row("n.slow", std::to_string(n.slow), n.slow > 3);
        row("n.late", std::to_string(n.late), n.late > 3);
    }
    row("n.delay", std::to_string(n.delay_ms) + " ms", n.delay_ms > 110);
    if (view.all) {
        char loss[16];
        snprintf(loss, sizeof(loss), "%.1f%%", static_cast<double>(n.loss * 100));
        std::replace(loss, loss + sizeof(loss), '.', text("p.comma")[0]);
        row("n.trip", std::to_string(n.trip_ms) + " ms", n.trip_ms > 25);
        row("n.data", std::to_string((n.kbits + 500) / 1000) + " Mbit/s", false);
        row("n.lost", loss, n.loss > 0.01f);
    }
    row("n.battery", view.battery < 0 ? "-" : std::to_string(view.battery) + "%",
        view.battery >= 0 && view.battery <= 15 && !view.charging);
    if (view.all) {
        float y = next();
        ui.text(18, y, text("n.heat"), 22, 500, SOFT);
        ui.text(right, y, text(view.heat >= 2 ? "n.heat.2" : view.heat ? "n.heat.1" : "n.heat.0"), 24, 650,
                view.heat >= 2 ? warn : TEXT, Align::Right);
    }
    return tall;
}
