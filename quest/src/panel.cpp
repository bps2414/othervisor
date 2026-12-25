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
constexpr Tint warm(const Tint &under, float part) // a little of the accent
{
    return {under.r + (ACCENT.r - under.r) * part, under.g + (ACCENT.g - under.g) * part, under.b + (ACCENT.b - under.b) * part, 1};
}

constexpr float RAIL = 292, LEFT = 332, RIGHT = 1236, WIDE = RIGHT - LEFT, TOP = 130;
constexpr float PAD = 24, HALF = LEFT + 448, ROW = 96; // inside a card; where its right side begins; a setting with two lines

constexpr uint32_t PS = 1u << 16, CREATE = 1u << 0, OPTIONS = 1u << 3, TOUCHPAD = 1u << 20;
constexpr float EYES_STANDING = 1.6f; // m

enum : uint32_t { // widget numbers; the same plus MOVING for a second animation of the widget
    TABS = 1, LANGUAGE = 10, CLOSE = 11, PADS = 20, SHOW = 30, STICK = 40, SIZE = 50, FAR, CURVE, CENTER, RESET, HEIGHT_OF, TILT,
    LEVELS = 60, HERTZ = 70, TEST = 80, BACK = 81, PROGRESS = 82, SWAPS = 100, AROUND = 110, FRAME = 120, AMBIENT = 125,
    POWER = 130, POSTURE = 135, SHARP = 140, SMOOTH = 145, TV = 150, AUDIO = 155, UPDATE = 160, MARK = 161, VISIT = 162, GUIDE = 163,
    FEEDBACK = 165, NUMBERS = 170, CORNER = 180, LOADING = 190, HELD = 200, MOVING = 1000,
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
                 i == chosen ? 650 : 500, ink, Align::Center, each - 12);
    }
    return picked;
}

void Panel::card(float y, float tall)
{
    ui_.box({LEFT, y, WIDE, tall}, 24, FIELD, FIELD, LINE.fade(0.7f), 2);
}

void Panel::label(float y, float tall, const std::string &name, const std::string &help, bool enabled, bool reopen)
{
    constexpr float ROOM = HALF - LEFT - PAD - 20;
    float base = help.empty() ? y + tall / 2 + 9 : y + 35;
    float wide = ui_.text(LEFT + PAD, base, name, 27, 620, enabled ? TEXT : FAINT, Align::Left, reopen ? ROOM - 170 : ROOM);
    if (reopen) { // a small sign after the name
        std::string words = text_("p.reopen");
        float room = ROOM - wide - 14, sign = std::min(ui_.measure(words, 18, 600) + 24, room);
        ui_.box({LEFT + PAD + wide + 14, base - 22, sign, 30}, 15, WARN.fade(0.14f));
        ui_.text(LEFT + PAD + wide + 14 + sign / 2, base - 1, words, 18, 600, WARN, Align::Center, sign - 20);
    }
    if (!help.empty())
        ui_.paragraph(LEFT + PAD, base + 27, ROOM, help, 20.5f, 450, enabled ? SOFT : FAINT, 1.16f);
}

void Panel::slider(uint32_t id, float y, float tall, const char *name, const std::string &help, const std::string &shown,
                   float &value, float low, float high, float step)
{
    label(y, tall, text_(name), help);
    Box track = {HALF + 14, y + tall / 2 - 5, RIGHT - PAD - 118 - HALF - 14, 10};
    touch(id, {HALF - 8, y + 6, track.w + 44, tall - 12}, true);
    if (active_ == id && pointer_.on) {
        float at = std::clamp((pointer_.x - track.x) / track.w, 0.0f, 1.0f);
        value = std::clamp(low + std::round(at * (high - low) / step) * step, low, high);
    }
    float lit = glow(id, hovered_ == id || active_ == id ? 1 : 0), knob = 17 + 4 * lit;
    auto place = [&](float of) { return track.x + track.w * (of - low) / (high - low); };
    float from = low < 0 ? place(0) : track.x, to = place(value); // from the middle, when there is less than nothing
    ui_.box(track, 5, STRONG);
    if (low < 0)
        ui_.box({from - 1.5f, track.y - 7, 3, 24}, 1.5f, STRONG);
    ui_.box({std::min(from, to), track.y, std::max(std::fabs(to - from), 2.0f), track.h}, 5, ACCENT);
    ui_.box({to - knob, track.y + 5 - knob, 2 * knob, 2 * knob}, knob, blend(ACCENT, ACCENT_LIGHT, lit));
    ui_.text(RIGHT - PAD, y + tall / 2 + 9, shown, 26, 600, TEXT, Align::Right, 92);
}

std::vector<std::string> Panel::options(const char *name, int count) const
{
    std::vector<std::string> out;
    for (int i = 0; i < count; i++)
        out.push_back(text_(std::string(name) + "." + std::to_string(i)));
    return out;
}

int Panel::row(uint32_t id, float y, const char *name, const std::vector<std::string> &options, int chosen, bool enabled,
               bool reopen, const std::string &help)
{
    int picked = choice(id, {HALF, y + 18, RIGHT - PAD + 4 - HALF, ROW - 36}, options, chosen, enabled);
    std::string words = help;
    if (words.empty()) {
        int about = chosen;
        for (int i = 0; i < static_cast<int>(options.size()); i++)
            if (hovered_ == id + 1 + static_cast<uint32_t>(i))
                about = i;
        words = text_(std::string(name) + "." + std::to_string(about) + "_d");
        if (words.empty())
            words = text_(std::string(name) + "_d");
    }
    label(y, ROW, text_(name), words, enabled, reopen);
    return picked;
}

void Panel::setting(uint32_t id, float y, const char *name, const std::vector<std::string> &options, int &value)
{
    if (int picked = row(id, y, name, options, value); picked >= 0)
        value = picked;
}

std::string Panel::told(const PanelView &view, const char *key, Asked &asked) const
{
    auto found = view.summary.find(key);
    std::string now = found == view.summary.end() ? "" : found->second;
    if (now == asked.value || clock_ > asked.until)
        asked.value.clear();
    return now.empty() || asked.value.empty() ? now : asked.value;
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
    ui_.text(LEFT + PAD, y, text_("p.version"), 24, 600, TEXT, Align::Left, 200);
    if (what == Offer::None) {
        ui_.text(RIGHT - PAD, y, words, 24, 480, SOFT, Align::Right, WIDE - 320);
        return;
    }
    ui_.text(RIGHT - 280, y, words, 24, 480, SOFT, Align::Right, WIDE - 280 - 150);
    if (button(UPDATE, {RIGHT - 264, y - 34, 252, 52}, text_(what == Offer::Ps5 ? "p.update_ps5" : "p.update_app"), true,
               !busy, 24))
        (what == Offer::Ps5 ? ask_.update_ps5 : ask_.update_app) = true;
}

void Panel::rail(bool notice)
{
    // The logo, as in brand/logo.svg: a visor with the sun in the gap for the nose.
    constexpr float UNIT = 60 / 64.0f;
    ui_.box({40, 40, 60, 60}, 15 * UNIT, NIGHT);
    ui_.box({40 + 9 * UNIT, 40 + 19 * UNIT, 46 * UNIT, 26 * UNIT}, 9 * UNIT, TEXT);
    ui_.box({40 + 19.5f * UNIT, 40 + 36.6f * UNIT, 25 * UNIT, 25 * UNIT}, 12.5f * UNIT, NIGHT);
    ui_.box({40 + 24.5f * UNIT, 40 + 41 * UNIT, 15 * UNIT, 15 * UNIT}, 7.5f * UNIT, tint(COLOR_SUN_TOP), tint(COLOR_SUN_BOTTOM));
    ui_.text(112, 81, "Othervisor", 30, 720, TEXT, Align::Left, RAIL - 120);
    static const struct {
        Icon icon;
        const char *text;
    } NAMES[PAGES] = {{Icon::Home, "p.home"}, {Icon::Screen, "p.screen"}, {Icon::Picture, "p.picture"}, {Icon::Person, "p.comfort"},
                      {Icon::Hand, "p.controllers"}, {Icon::Sound, "p.room"}, {Icon::Wifi, "p.connection"}};
    constexpr float FIRST = 124, EACH = 76, TALL = 66;
    float place = glow(TABS + MOVING, static_cast<float>(tab_));
    ui_.box({24, FIRST + EACH * place, RAIL - 48, TALL}, 20, ACCENT.fade(0.16f));
    ui_.box({24, FIRST + EACH * place + 18, 5, TALL - 36}, 2.5f, ACCENT);
    for (int i = 0; i < PAGES; i++) {
        uint32_t id = TABS + static_cast<uint32_t>(i);
        Box at = {24, FIRST + EACH * static_cast<float>(i), RAIL - 48, TALL};
        if (touch(id, at, true)) {
            tab_ = i;
            test_page_ = false;
        }
        float lit = glow(id, hovered_ == id && i != tab_ ? 1 : 0);
        if (lit > 0)
            ui_.box(at, 20, LINE.fade(0.6f * lit));
        Tint ink = i == tab_ ? TEXT : blend(SOFT, TEXT, lit);
        ui_.icon(NAMES[i].icon, 66, at.y + TALL / 2, 36, i == tab_ ? ACCENT : ink);
        ui_.text(100, at.y + TALL / 2 + 9, text_(NAMES[i].text), 27, i == tab_ ? 650 : 520, ink, Align::Left, RAIL - 136);
        if (notice && i == CONNECTION)
            ui_.box({RAIL - 44, at.y + 12, 12, 12}, 6, ACCENT);
    }
    static const char *const CODES[] = {"", "en", "pt-BR", "es"};
    Box at = {24, HEIGHT - 104, RAIL - 48, 76};
    if (touch(LANGUAGE, at, true)) {
        size_t now = 0;
        while (now < std::size(CODES) - 1 && settings_.language != CODES[now])
            now++;
        settings_.language = CODES[(now + 1) % std::size(CODES)];
    }
    float lit = glow(LANGUAGE, hovered_ == LANGUAGE ? 1 : 0);
    ui_.box(at, 20, LINE.fade(0.6f * lit));
    ui_.icon(Icon::Globe, 66, at.y + 38, 32, blend(SOFT, TEXT, lit));
    ui_.text(100, at.y + 32, text_("p.language"), 19, 480, SOFT, Align::Left, RAIL - 136);
    ui_.text(100, at.y + 58, text_(settings_.language.empty() ? "p.automatic" : "_name"), 23, 560, blend(SOFT, TEXT, lit),
             Align::Left, RAIL - 136);
}

void Panel::status(const PanelView &view, float right)
{
    const DeviceFacts &facts = view.facts;
    if (facts.battery >= 0) {
        bool low = facts.battery <= 15 && !facts.charging;
        Tint ink = low ? WARN : facts.charging ? GOOD : SOFT;
        right -= ui_.text(right, 78, std::to_string(facts.battery) + "%", 24, 600, low ? WARN : TEXT, Align::Right) + 56;
        ui_.box({right, 58, 40, 24}, 7, {}, {}, ink, 2.5f);
        ui_.box({right + 41, 65, 4, 10}, 2, ink);
        ui_.box({right + 5, 63, std::max(30 * static_cast<float>(facts.battery) / 100, 3.0f), 14}, 3, ink);
        right -= 30;
    }
    ui_.text(right, 78, view.clock, 24, 600, TEXT, Align::Right);
}

void Panel::page_home(const PanelView &view)
{
    auto known = [&](const char *key) {
        auto found = view.summary.find(key);
        return found == view.summary.end() ? std::string() : found->second;
    };
    bool in_vr = known("vr") == "1" || view.game_video;
    std::string game = known("game");
    std::string state = !view.linked ? text_("p.no_ps5")
                        : in_vr ? phrase("p.in_vr", game.empty() ? text_("p.a_game") : game) : text_("p.on_screen");
    ui_.box({LEFT, TOP, WIDE, 84}, 24, view.linked ? warm(FIELD, 0.10f) : FIELD, FIELD, (view.linked ? ACCENT : WARN).fade(0.35f), 2);
    ui_.box({LEFT + PAD + 2, TOP + 35, 14, 14}, 7, view.linked ? GOOD : WARN);
    ui_.text(LEFT + PAD + 34, TOP + 52, state, 29, 640, TEXT, Align::Left, WIDE - 2 * PAD - 40);

    static const struct {
        const char *text;
        uint32_t bit;
    } KEYS[] = {{"PS", PS}, {"Create", CREATE}, {"Touchpad", TOUCHPAD}, {"Options", OPTIONS}};
    float each = (WIDE - 3 * 16) / 4;
    ui_.text(LEFT + 4, TOP + 124, text_("p.keys"), 26, 620, TEXT, Align::Left, WIDE);
    for (int i = 0; i < 4; i++) {
        uint32_t id = PADS + static_cast<uint32_t>(i);
        button(id, {LEFT + (each + 16) * static_cast<float>(i), TOP + 142, each, 84}, KEYS[i].text, !i, !view.ps5.empty(), 30);
        if (active_ == id && pointer_.down)
            ask_.buttons |= KEYS[i].bit;
    }
    ui_.text(LEFT + 4, TOP + 258, text_("p.hold"), 21, 450, SOFT, Align::Left, WIDE);

    float y = TOP + 284;
    card(y, 3 * ROW + 12);
    ask_.screen = row(SHOW, y + 6, "p.show", {text_("p.show_auto"), text_("p.show_screen")}, view.screen_asked && in_vr, in_vr, false,
                      in_vr ? "" : text_("p.show_off"));
    auto action = [&](uint32_t id, float at, const char *name, const char *key, bool accent, bool enabled) {
        label(at, ROW, text_(name), text_(std::string(name) + "_d"));
        return button(id, {RIGHT - PAD + 4 - 300, at + 16, 300, ROW - 32}, text_(key), accent, enabled);
    };
    if (action(CENTER, y + 6 + ROW, "p.center", "p.recenter", true, true))
        ask_.recenter = true;
    if (action(MARK, y + 6 + 2 * ROW, "p.mark_title", view.marked ? "p.marked" : "p.mark", false, view.linked && !view.marked))
        ask_.mark = true;
}

void Panel::page_screen()
{
    char comma = text_("p.comma")[0];
    constexpr float EACH = 70;
    card(TOP, 3 * EACH + 8);
    slider(SIZE, TOP + 4, EACH, "p.size", "", meters(settings_.width, comma), settings_.width, Settings::MIN_WIDTH,
           Settings::MAX_WIDTH, 0.1f);
    slider(FAR, TOP + 4 + EACH, EACH, "p.distance", "", meters(settings_.distance, comma), settings_.distance,
           Settings::MIN_DISTANCE, Settings::MAX_DISTANCE, 0.1f);
    long percent = std::lround(settings_.curve * 100);
    slider(CURVE, TOP + 4 + 2 * EACH, EACH, "p.curve", "", percent ? std::to_string(percent) + "%" : text_("p.flat"),
           settings_.curve, 0, 1, 0.05f);
    float each = (WIDE - 16) / 2, y = TOP + 234;
    if (button(CENTER, {LEFT, y, each, 62}, text_("p.recenter"), true))
        ask_.recenter = true;
    if (button(RESET, {LEFT + each + 16, y, each, 62}, text_("p.default"), false)) {
        Settings fresh;
        settings_.width = fresh.width;
        settings_.distance = fresh.distance;
        settings_.curve = fresh.curve;
    }
    y += 78;
    card(y, 120 + 2 * ROW);
    ui_.text(LEFT + PAD, y + 38, text_("p.around"), 27, 620, TEXT, Align::Left, WIDE - 2 * PAD); // five names: a line of their own
    if (int around = choice(AROUND, {LEFT + PAD - 4, y + 54, WIDE - 2 * PAD + 8, 58}, options("p.around", 5), settings_.around);
        around >= 0)
        settings_.around = around;
    setting(FRAME, y + 116, "p.frame", options("p.frame", 3), settings_.frame);
    bool lights = settings_.around != 4; // nothing around to light
    if (int ambient = row(AMBIENT, y + 116 + ROW, "p.ambient", {text_("p.off"), text_("p.on")}, settings_.ambient && lights, lights);
        ambient >= 0)
        settings_.ambient = ambient;
}

void Panel::menu_mark(float x, float y, float size, const Tint &color)
{
    for (int line = -1; line <= 1; line++)
        ui_.box({x - size / 2, y - size * 0.08f + size * 0.34f * static_cast<float>(line), size, size * 0.16f}, size * 0.08f, color);
}

// The two controllers seen from the front, and what each part is on the PS5 with the swaps chosen. What is pressed lights up.
void Panel::controllers(float left, float top, float s)
{
    const Tint body = blend(AREA, LINE, 0.6f), dull = blend(LINE, STRONG, 0.4f), wire = SOFT.fade(0.55f);
    uint32_t next = HELD;
    auto part = [&](float pressed) { return blend(dull, ACCENT, glow(next++, pressed)); };
    auto held = [&](uint32_t bit) { return held_ & bit ? 1.0f : 0.0f; };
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

        ui_.box(place(239, 126, 62, 112), 28 * s, body, AREA, STRONG, 2 * s);
        Tint fill = part(grip_[hand]);
        ui_.box(place(294, 164, 15, 46), 7 * s, fill, fill, SOFT, 1.5f * s); // grip
        disc(270, 96, 168, {}, STRONG, 7);
        disc(270, 96, 122, body, STRONG, 2);
        fill = part(trigger_[hand]);
        ui_.box(place(238, 2, 64, 32), 13 * s, fill, fill, SOFT, 1.5f * s); // trigger
        disc(243, 92, 48, part(held(hand ? AVR_BUTTON_STICK_RIGHT : AVR_BUTTON_STICK_LEFT)), SOFT, 1.5f); // stick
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
            uint32_t bit;
        } KEYS[2][2] = {{{"Y", Icon::Triangle, Icon::Triangle, 301, 68, AVR_BUTTON_Y}, {"X", Icon::Square, Icon::Square, 298, 110, AVR_BUTTON_X}},
                        {{"B", Icon::Circle, Icon::Cross, 301, 68, AVR_BUTTON_B}, {"A", Icon::Cross, Icon::Circle, 298, 110, AVR_BUTTON_A}}};
        for (const auto &key : KEYS[hand]) {
            line(key.x + 16, 378, key.y);
            disc(key.x, key.y, 34, part(held(key.bit)), SOFT, 1.5f);
            Box at = place(key.x, key.y, 0, 0), end = place(400, key.y, 0, 0);
            ui_.text(at.x, at.y + 7 * s, key.name, 20 * s, 650, TEXT, Align::Center);
            ui_.icon(settings_.swap_ab ? key.swapped : key.icon, end.x, end.y, 26 * s, ACCENT);
        }
        disc(264, 140, 24, hand ? dull : part(held(AVR_BUTTON_MENU)), hand ? STRONG : SOFT, 1.5f);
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

void Panel::page_controllers()
{
    controllers(LEFT, TOP - 4, 1);
    combinations(LEFT, TOP + 240, WIDE, 34, 21.5f);
    float y = TOP + 386, each = (WIDE - 2 * PAD - 32) / 3;
    card(y, 100 + ROW);
    ui_.text(LEFT + PAD, y + 34, text_("p.swap"), 27, 620, TEXT, Align::Left, WIDE - 2 * PAD);
    const std::pair<const char *, int *> swaps[] = {{"p.swap.ab", &settings_.swap_ab},
                                                    {"p.swap.trigger", &settings_.swap_grip},
                                                    {"p.swap.sticks", &settings_.swap_sticks}};
    for (int i = 0; i < 3; i++) {
        bool on = *swaps[i].second;
        Box at = {LEFT + PAD + (each + 16) * static_cast<float>(i), y + 46, each, 54};
        if (button(SWAPS + static_cast<uint32_t>(i), at, text_(swaps[i].first), on, true, 24))
            *swaps[i].second = !on;
        if (on)
            ui_.icon(Icon::Good, at.x + 28, at.y + 27, 24, ON_ACCENT);
    }
    setting(STICK, y + 102, "p.stick", {text_("p.stick_normal"), text_("p.stick_dpad")}, settings_.left_dpad);
    if (button(GUIDE, {LEFT, y + 100 + ROW + 12, WIDE, 52}, text_("p.guide_again"), false, true, 24))
        ask_.guide = true;
}

// Shown by itself with the first picture: the drawing, and then the one thing to know by heart.
void Panel::draw_guide(const PanelView &view)
{
    bool trying = guide_ == Guide::Trying, done = guide_ == Guide::Done;
    ui_.text(WIDTH / 2.0f, 82, text_(done ? "p.try_done" : trying ? "p.try" : "p.guide"), 42, 700, done ? GOOD : TEXT, Align::Center,
             WIDTH - 120);
    controllers((WIDTH - 904 * 1.3f) / 2, 126, 1.3f);
    if (!trying && !done) {
        combinations(80, 466, WIDTH - 160, 56, 27);
        ui_.text(WIDTH / 2.0f, 744, text_("p.guide_end"), 27, 560, ACCENT_LIGHT, Align::Center, WIDTH - 120);
        return;
    }
    ui_.text(WIDTH / 2.0f, 506, text_(done ? "p.try_done_d" : "p.try_d"), 29, 500, TEXT, Align::Center, WIDTH - 160);
    const std::pair<const char *, bool> keys[] = {{"p.try.left_trigger", view.trigger[0] > 0.6f},
                                                  {"p.try.left_stick", (view.held & AVR_BUTTON_STICK_LEFT) != 0},
                                                  {"p.try.right_stick", (view.held & AVR_BUTTON_STICK_RIGHT) != 0},
                                                  {"p.try.right_trigger", view.trigger[1] > 0.6f}};
    constexpr float EACH = (WIDTH - 160 - 3 * 20) / 4.0f;
    for (int i = 0; i < 4; i++) {
        Box at = {80 + (EACH + 20) * static_cast<float>(i), 552, EACH, 108};
        float on = glow(HELD + 60 + static_cast<uint32_t>(i), keys[i].second || done ? 1 : 0);
        Tint fill = blend(FIELD, done ? GOOD : ACCENT, on);
        ui_.box(at, 24, fill, fill, blend(STRONG, fill, on), 2);
        float middle = at.x + EACH / 2;
        ui_.text(middle, at.y + 50, text_(keys[i].first), 25, 640, blend(TEXT, ON_ACCENT, on), Align::Center, EACH - 28);
        ui_.text(middle, at.y + 80, text_(i == 0 || i == 3 ? "p.try.pull" : "p.try.click"), 21, 480, blend(SOFT, ON_ACCENT, on),
                 Align::Center, EACH - 28);
    }
    if (trying) {
        std::string words = text_("p.try_skip");
        float wide = ui_.text(WIDTH / 2.0f + 18, 732, words, 24, 520, SOFT, Align::Center, WIDTH - 200);
        menu_mark(WIDTH / 2.0f - wide / 2 - 6, 724, 22, SOFT);
    }
}

void Panel::page_picture(const PanelView &view)
{
    static const struct {
        const char *name, *size;
    } LEVEL[] = {{"economy", "1080p"}, {"recommended", "1440p"}, {"maximum", "4K"}};
    std::string level = told(view, "level", level_);
    bool ready = view.summary.count("level") != 0;
    float each = (WIDE - 32) / 3;
    for (int i = 0; i < 3; i++) {
        uint32_t id = LEVELS + static_cast<uint32_t>(i);
        Box at = {LEFT + (each + 16) * static_cast<float>(i), TOP, each, 164};
        bool chosen = level == LEVEL[i].name;
        if (touch(id, at, ready) && !chosen) {
            ask_.level = LEVEL[i].name;
            level_ = {LEVEL[i].name, clock_ + 4};
        }
        float lit = glow(id, hovered_ == id ? 1 : 0), on = glow(id + MOVING, chosen ? 1 : 0);
        Tint fill = blend(blend(FIELD, AREA, lit), warm(AREA, 0.18f), on);
        std::string name = std::string("level.") + LEVEL[i].name;
        ui_.box(at, 24, fill, blend(fill, NIGHT, 0.35f), blend(blend(LINE, STRONG, lit), ACCENT, on), 2 + on);
        float x = at.x + PAD;
        ui_.text(x, at.y + 44, text_(name), 31, 680, ready ? blend(TEXT, ACCENT_LIGHT, on) : FAINT, Align::Left, each - 100);
        ui_.text(x, at.y + 76, LEVEL[i].size, 24, 600, SOFT);
        ui_.paragraph(x, at.y + 108, each - 2 * PAD, text_(name + "_d"), 21, 450, SOFT, 1.25f);
        if (on > 0) {
            ui_.box({at.x + each - 58, at.y + 22, 34, 34}, 17, ACCENT.fade(on));
            ui_.icon(Icon::Good, at.x + each - 41, at.y + 39, 24, ON_ACCENT.fade(on));
        }
    }
    ui_.text(LEFT + 4, TOP + 194, text_(!ready ? "p.level_no_ps5" : level == "custom" ? "p.level_custom" : "p.level_note"), 21, 500,
             ready && level == "custom" ? WARN : SOFT, Align::Left, WIDE - 8);

    // The game makes 60 frames: only the rates that show each one for the same time.
    std::vector<int> rates = {0};
    for (uint16_t rate : view.facts.rates)
        if (rate % 60 == 0)
            rates.push_back(rate);
    std::vector<std::string> names;
    int chosen = 0;
    for (size_t i = 0; i < rates.size(); i++) {
        names.push_back(i ? std::to_string(rates[i]) + " Hz" : text_("p.auto"));
        if (rates[i] == settings_.hz)
            chosen = static_cast<int>(i);
    }
    float y = TOP + 216;
    card(y, 4 * ROW + 12);
    std::string now = view.rate ? " " + phrase("p.hz_now", std::to_string(view.rate)) : "";
    if (int hz = row(HERTZ, y + 6, "p.hz", names, chosen, true, false, text_("p.hz_d") + now); hz >= 0)
        settings_.hz = rates[static_cast<size_t>(hz)];
    std::vector<std::string> power = {text_("p.auto"), text_("p.performance.1"), text_("p.performance.2")};
    if (int picked = row(POWER, y + 6 + ROW, "p.performance", power, settings_.power, true, false, view.cooling ? text_("p.hot") : ""); picked >= 0)
        settings_.power = picked;
    setting(SMOOTH, y + 6 + 2 * ROW, "p.smooth", {text_("p.off"), text_("p.on")}, settings_.smooth);
    setting(SHARP, y + 6 + 3 * ROW, "p.sharp", options("p.sharp", 3), settings_.sharp);
}

// What the person feels, more than sees. The headset puts the height and the tilt in every pose it sends: at once, in any game.
void Panel::page_comfort(const PanelView &view)
{
    auto sign = [](int value, const char *unit) { return (value > 0 ? "+" : "") + std::to_string(value) + unit; };
    card(TOP, 3 * ROW + 12);
    if (int seated = row(POSTURE, TOP + 6, "p.posture", options("p.posture", 2), settings_.seated); seated >= 0) {
        settings_.seated = seated;
        // As high as the eyes of someone standing; without a floor to measure from, what a chair usually takes away.
        float missing = view.eyes > 0.5f ? EYES_STANDING - view.eyes : 0.4f;
        settings_.height = seated ? std::clamp(static_cast<int>(std::lround(missing * 100)), 0, Settings::MAX_HEIGHT) : 0;
    }
    float height = static_cast<float>(settings_.height), tilt = static_cast<float>(settings_.tilt);
    slider(HEIGHT_OF, TOP + 6 + ROW, ROW, "p.height", text_("p.height_d"), sign(settings_.height, " cm"), height, Settings::MIN_HEIGHT,
           Settings::MAX_HEIGHT, 1);
    slider(TILT, TOP + 6 + 2 * ROW, ROW, "p.tilt", text_("p.tilt_d"), sign(settings_.tilt, "°"), tilt, -Settings::MAX_TILT,
           Settings::MAX_TILT, 1);
    settings_.height = static_cast<int>(std::lround(height));
    settings_.tilt = static_cast<int>(std::lround(tilt));
    float y = TOP + 3 * ROW + 28;
    card(y, 2 * ROW + 12);
    setting(LOADING, y + 6, "p.loading", options("p.loading", 3), settings_.loading);
    setting(FEEDBACK, y + 6 + ROW, "p.feedback", {text_("p.off"), text_("p.on")}, settings_.feedback);
    y += 2 * ROW + 12 + 34;
    ui_.paragraph(LEFT + 4, y, WIDE - 8, text_("p.comfort_note"), 21, 450, SOFT);
}

// For who is not wearing it.
void Panel::page_room(const PanelView &view)
{
    ui_.text(LEFT + 4, TOP + 24, text_("p.tv"), 27, 620, TEXT, Align::Left, WIDE);
    float each = (WIDE - 3 * 16) / 4;
    int about = settings_.tv;
    for (int i = 0; i < 4; i++) { // each one as it looks
        uint32_t id = TV + static_cast<uint32_t>(i);
        Box at = {LEFT + (each + 16) * static_cast<float>(i), TOP + 42, each, 158};
        if (touch(id, at, true))
            settings_.tv = i;
        about = hovered_ == id ? i : about;
        float lit = glow(id, hovered_ == id ? 1 : 0), on = glow(id + MOVING, settings_.tv == i ? 1 : 0);
        Tint fill = blend(blend(FIELD, AREA, lit), warm(AREA, 0.18f), on), glass = blend(LINE, STRONG, 0.25f), ink = blend(SOFT, ACCENT, on);
        ui_.box(at, 22, fill, fill, blend(blend(LINE, STRONG, lit), ACCENT, on), 2 + on);
        Box tv = {at.x + each / 2 - 68, at.y + 20, 136, 77};
        ui_.box(tv, 9, glass, blend(glass, NIGHT, 0.5f), SOFT.fade(0.7f), 2);
        if (i == 0)
            ui_.icon(Icon::Globe, tv.x + tv.w / 2, tv.y + tv.h / 2, 40, ink);
        if (i == 2) {
            ui_.box({tv.x + 7, tv.y + 7, 34, 11}, 3, ink);
            ui_.box({tv.x + tv.w - 53, tv.y + tv.h - 18, 46, 11}, 3, ink);
        }
        if (i == 3)
            ui_.box({tv.x + 24, tv.y + tv.h - 21, tv.w - 48, 12}, 6, ink);
        ui_.text(at.x + each / 2, at.y + 132, text_("p.tv." + std::to_string(i)), 24, settings_.tv == i ? 650 : 540,
                 settings_.tv == i ? TEXT : blend(SOFT, TEXT, lit), Align::Center, each - 24);
    }
    ui_.text(LEFT + 4, TOP + 232, text_("p.tv." + std::to_string(about) + "_d"), 21, 450, SOFT, Align::Left, WIDE - 8);

    static const char *const WHERE[] = {"tv", "headset", "both"};
    std::string audio = told(view, "audio", audio_);
    int chosen = -1;
    for (int i = 0; i < 3; i++)
        if (audio == WHERE[i])
            chosen = i;
    float y = TOP + 256;
    card(y, ROW + 12);
    int picked = row(AUDIO, y + 6, "p.audio", options("p.audio", 3), std::max(chosen, 0), chosen >= 0, chosen >= 0,
                     chosen >= 0 ? "" : text_(view.summary.empty() ? "p.level_no_ps5" : "p.needs_update"));
    if (picked >= 0) {
        ask_.audio = WHERE[picked];
        audio_ = {WHERE[picked], clock_ + 4};
    }

    y += ROW + 28;
    ui_.box({LEFT, y, WIDE, 150}, 26, warm(AREA, 0.10f), warm(AREA, 0.24f), ACCENT.fade(0.35f), 2);
    ui_.text(LEFT + 30, y + 46, text_("p.visit_title"), 31, 680, TEXT, Align::Left, WIDE - 380);
    ui_.paragraph(LEFT + 30, y + 80, WIDE - 380, text_("p.visit_d"), 21.5f, 450, blend(SOFT, TEXT, 0.6f), 1.22f);
    bool ready = clock_ < visit_until_;
    if (button(VISIT, {RIGHT - 300, y + 36, 272, 78}, text_(ready ? "p.visit_done" : "p.visit"), true, chosen >= 0 && !ready)) {
        ask_.visit = true;
        settings_.tv = AVR_TV_CLEAN;
        audio_ = {"both", clock_ + 4};
        visit_until_ = clock_ + 4;
    }
    ui_.paragraph(LEFT + 4, y + 186, WIDE - 8, text_("p.room_note"), 21, 450, SOFT);
}

void Panel::page_connection(const PanelView &view)
{
    ui_.box({LEFT, TOP, WIDE, 112}, 26, warm(AREA, 0.10f), warm(AREA, 0.24f), ACCENT.fade(0.35f), 2);
    ui_.text(LEFT + 30, TOP + 44, text_("p.test_title"), 30, 680, TEXT, Align::Left, WIDE - 370);
    ui_.paragraph(LEFT + 30, TOP + 74, WIDE - 370, text_("p.test_d"), 21, 450, blend(SOFT, TEXT, 0.6f), 1.2f);
    if (button(TEST, {RIGHT - 300, TOP + 20, 272, 72}, text_("p.test"), true)) {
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
        ui_.box({x, TOP + 126, each, 88}, 20, FIELD, FIELD, LINE.fade(0.7f), 2);
        ui_.text(x + 20, TOP + 158, text_(tiles[i].first), 20.5f, 500, SOFT, Align::Left, each - 36);
        ui_.text(x + 20, TOP + 198, tiles[i].second, 31, 650, (i == 3 && network) || (i == 0 && slow) ? WARN : TEXT,
                 Align::Left, each - 36);
    }
    if (view.linked) {
        const char *health = network ? "health.network" : view.loading ? "health.loading" : slow ? "health.game" : "health.good";
        Tint ink = network || slow || view.loading ? WARN : GOOD;
        ui_.box({LEFT + 6, TOP + 232, 12, 12}, 6, ink);
        ui_.text(LEFT + 28, TOP + 246, text_(health), 22, 560, ink, Align::Left, WIDE - 32);
    }
    float y = TOP + 264;
    card(y, ROW + 84);
    setting(NUMBERS, y + 6, "p.meter", options("p.meter", 3), settings_.numbers);
    if (int corner = choice(CORNER, {LEFT + PAD - 4, y + ROW + 10, WIDE - 2 * PAD + 8, 58}, options("p.corner", 5), settings_.corner,
                            settings_.numbers != 0);
        corner >= 0)
        settings_.corner = corner;
    y += ROW + 98;
    constexpr float EACH = 54;
    card(y, 3 * EACH + 8);
    y += 4;
    auto line = [&](const std::string &name, const std::string &value) {
        ui_.text(LEFT + PAD, y + 36, name, 24, 600, TEXT, Align::Left, 300);
        ui_.text(RIGHT - PAD, y + 36, value, 24, 480, SOFT, Align::Right, WIDE - 380);
        ui_.box({LEFT + PAD, y + EACH, WIDE - 2 * PAD, 1.5f}, 0, LINE.fade(0.8f));
        y += EACH;
    };
    const DeviceFacts &facts = view.facts;
    std::string wifi = text_("p.no_wifi");
    if (facts.wifi)
        wifi = "Wi-Fi " + std::string(facts.megahertz >= 5925 ? "6" : facts.megahertz >= 4900 ? "5" : "2.4") +
               " GHz, " + std::to_string(facts.signal) + " dBm";
    line(text_("p.path"), wifi);
    line("PS5", view.ps5.empty() ? text_("p.none") : view.linked ? view.ps5 : view.ps5 + "  ·  " + text_("p.silent"));
    version(view, y + 36);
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
    held_ = view.held;
    for (int hand = 0; hand < 2; hand++)
        trigger_[hand] = view.trigger[hand], grip_[hand] = view.grip[hand];
    ui_.begin();
    ui_.box({0, 0, WIDTH, HEIGHT}, 44, AREA, NIGHT, STRONG.fade(0.8f), 2);
    if (guide_ != Guide::None) {
        draw_guide(view);
        return ask_;
    }
    ui_.box({RAIL, 40, 2, HEIGHT - 80}, 0, LINE.fade(0.7f));
    rail(offer(view) != Offer::None);
    static const char *const NAMES[PAGES] = {"p.home", "p.screen", "p.picture", "p.comfort", "p.controllers", "p.room", "p.connection"};
    std::string name = NAMES[tab_];
    ui_.text(LEFT, 74, text_(test_page_ ? "p.test_title" : name + "_title"), 38, 700, TEXT, Align::Left, WIDE - 330);
    if (!test_page_) // what one finds here
        ui_.text(LEFT, 107, text_(name + "_sub"), 21.5f, 450, SOFT, Align::Left, WIDE - 80);
    Box close = {RIGHT - 60, 40, 60, 60};
    if (touch(CLOSE, close, true))
        ask_.close = true;
    float lit = glow(CLOSE, hovered_ == CLOSE ? 1 : 0);
    ui_.box(close, 30, blend(AREA, LINE, lit), blend(AREA, LINE, lit), LINE, 2);
    ui_.icon(Icon::Close, close.x + 30, close.y + 30, 34, blend(SOFT, TEXT, lit));
    status(view, close.x - 28);
    if (test_page_)
        page_test(view);
    else if (tab_ == HOME)
        page_home(view);
    else if (tab_ == SCREEN)
        page_screen();
    else if (tab_ == PICTURE)
        page_picture(view);
    else if (tab_ == COMFORT)
        page_comfort(view);
    else if (tab_ == CONTROLLERS)
        page_controllers();
    else if (tab_ == ROOM)
        page_room(view);
    else
        page_connection(view);
    if (pointer_.on) {
        float size = pointer_.down ? 9 : 12;
        ui_.box({pointer_.x - size - 3, pointer_.y - size - 3, 2 * size + 6, 2 * size + 6}, size + 3, NIGHT.fade(0.55f));
        ui_.box({pointer_.x - size, pointer_.y - size, 2 * size, 2 * size}, size, pointer_.down ? ACCENT : TEXT);
    }
    ask_.tick = hovered_ && hovered_ != before;
    ask_.press = pressed_ && active_;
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
