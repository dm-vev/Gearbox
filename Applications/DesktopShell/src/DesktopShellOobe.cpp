// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
// Layer 4 — World1 Applications / GbxApplications (DesktopShell)
// DesktopShellOobe.cpp
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include <algorithm>
#include <array>
namespace gbx::apps::desktop_shell
{
namespace
{
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using sv = std::string_view;
constexpr std::array<std::int16_t, 6U> kTzOffsets{180, 0, 60, -300, 540, 0};
constexpr std::string_view kMask = "********************************";
std::array<LiveWifiScanEntry, 8> g_networks{};
std::size_t g_count{};
std::string_view g_notice{};
template <class Field>
bool EditField(Field& field, const ShellInputEvent& ev, bool digits = false) noexcept
{
    if (ev.key == ShellKey::Backspace && !field.empty())
    {
        const auto len = foundation::utf8::safe_prefix_length(field.view(), field.size() - 1);
        field = Field{field.view().substr(0, len)};
        return true;
    }
    return ev.key == ShellKey::Char && ev.ascii >= (digits ? '0' : ' ') &&
           ev.ascii <= (digits ? '9' : '~') && field.append_char(ev.ascii);
}
bool AcceptWifi(DesktopShell& shell, OobeConfig& ob) noexcept
{
    auto* ctx = shell.LiveContext();
    const auto cursor = ob.m_cursor;
    g_notice = {};
    if (cursor == 0)
    {
        ob.m_wifiSsid.clear();
        ob.m_wifiPassword.clear();
        return true;
    }
    if (cursor == 1)
    {
        std::size_t found = 0;
        const auto scan = ctx ? ctx->scanWifiNetworks : nullptr;
        const bool ok = scan && scan(ctx->hostCtx, g_networks.data(), g_networks.size(), found);
        g_count = ok ? std::min(found, g_networks.size()) : 0;
        g_notice = g_count ? sv{}
                   : ok    ? shell.Tr("No networks found", "Сети не найдены")
                           : shell.Tr("Wi-Fi offline on host", "Wi-Fi недоступен");
        return false;
    }
    if (cursor < g_count + 2)
    {
        const auto name = g_networks[cursor - 2].ssid.view();
        if (name.empty() || name.size() > ob.m_wifiSsid.capacity())
        {
            g_notice = shell.Tr("Invalid SSID", "Неверный SSID");
            return false;
        }
        ob.m_wifiPassword.clear();
        (void)ob.m_wifiSsid.assign(name);
    }
    if (ob.m_wifiSsid.empty() || cursor != g_count + 3)
    {
        ob.m_cursor = g_count + (ob.m_wifiSsid.empty() ? 2 : 3);
        return false;
    }
    const bool ok = !ctx || !ctx->connectWifi ||
                    ctx->connectWifi(ctx->hostCtx, ob.m_wifiSsid.view(), ob.m_wifiPassword.view());
    g_notice = ok ? sv{} : shell.Tr("Connection failed", "Ошибка подключения");
    return ok;
}
void ApplyBridge(DesktopShellLiveContext* ctx, OobeConfig& ob) noexcept
{
    if (ob.m_cursor == 2)
    {
        ob.m_bridgeHost.clear();
        ob.m_bridgeToken.clear();
    }
    else if (ob.m_bridgeHost.empty())
    {
        (void)ob.m_bridgeHost.assign(kDefaultBridgeHost);
    }
    if (ctx)
    {
        ctx->bridgeStatus.endpoint = ob.m_bridgeHost;
        if (ctx->configureBridge)
        {
            (void)ctx->configureBridge(ctx->hostCtx, ob.m_bridgeHost.view(),
                                       ob.m_bridgeToken.view());
        }
    }
}
using R = E72Renderer;
using F = E72FontFace;
using I = E72IconId;
constexpr auto ink = R::C565(0x1906U), blue = R::C565(0x0359U), silver = R::C565(0x8C51U);
constexpr auto white = R::C565(0xFFFFU), green = R::C565(0x2C65U);
void DrawDialog(api::graphics::Rgb565Canvas& c, const DesktopShell& s, int step) noexcept
{
    constexpr I icons[]{I::Profiles, I::Internet, I::ControlPanel, I::Security, I::Mesh, I::Clock};
    static constexpr sv text[][4]{
        {"Language", "Язык", "Choose your language", "Выберите язык"},
        {"WLAN setup", "Настройка WLAN", "Connect or stay offline", "Выберите сеть"},
        {"Bridge server", "Сервер Bridge", "Pair your device", "Сопряжение устройства"},
        {"Device PIN", "PIN устройства", "Enter 4-8 digits", "Введите 4-8 цифр"},
        {"LoRa region", "Регион LoRa", "Select frequency band", "Выберите диапазон"},
        {"Time zone", "Часовой пояс", "Set local time", "Местное время"}};
    R::FillRoundRect(c, 6, 30, 308, 182, 8, ink, 120);
    detail::DrawBevelBox(c, 6, 28, 308, 182, 8, white, R::C565(0xDEFCU), ink);
    R::FillRoundGradV(c, 8, 30, 304, 39, 6, R::C565(0xF79EU), R::C565(0xCE59U));
    R::FillRect(c, 8, 66, 304, 123, R::C565(0xF7BEU));
    R::DrawLine(c, 8, 66, 311, 66, silver);
    R::DrawLine(c, 8, 189, 311, 189, silver);
    R::DrawIcon(c, icons[step], E72IconSize::S32, 14, 32);
    R::DrawTextVertCentered(c, 53, 30, 18, text[step][s.IsRussian()], ink, F::Title16, 158);
    R::DrawTextVertCentered(c, 53, 48, 16, text[step][2 + s.IsRussian()], ink, F::Small13, 248);
    for (int i = 0; i < 6; ++i)
    {
        const int x = 220 + 15 * i;
        R::FillRoundRect(c, x, 37, 9, 9, 4, i < step ? green : i == step ? blue : silver);
        R::StrokeRoundRect(c, x - 1, 36, 11, 11, 5, white);
    }
    const auto hint = s.Tr("Arrows: Choose · Enter: Select", "Стрелки: Выбор · Enter: Далее");
    R::DrawTextVertCentered(c, 160, 189, 19, g_notice.empty() ? hint : g_notice,
                            g_notice.empty() ? ink : R::C565(0xA000U), F::Small13, 288,
                            E72TextAlign::Center);
}
constexpr int kRows[]{2, 4, 3, 2, 4, 6};
struct Layout
{
    int step{}, cur{}, nets = step == int(OobeStep::Wifi) ? int(g_count) : 0;
    int hidden = std::max(0, nets - 3), skip = std::clamp(cur - 4, 0, hidden);
    int count = kRows[step] + nets - hidden, h = std::min(48, 120 / count),
        top = 128 - count * h / 2;
};
void DrawWizard(const void* ctx, api::graphics::Rgb565Canvas& c, std::int32_t, std::int32_t,
                std::int32_t, std::int32_t) noexcept
{
    const auto& s = *static_cast<const DesktopShell*>(ctx);
    const auto& ob = s.Security().m_oobe;
    const Layout p{ob.m_step, ob.m_cursor};
    DrawDialog(c, s, p.step);
    using Row = std::array<sv, 3>;
    static constexpr Row languages[]{{"English"}, {"Русский"}};
    const Row wlan[]{Row{s.Tr("Continue offline", "Без подключения")},
                     {s.Tr("Scan WLAN networks", "Поиск сетей WLAN")},
                     {"SSID", ob.m_wifiSsid.view(), s.Tr("Network name", "Имя сети")},
                     {s.Tr("Pass", "Пароль"), kMask.substr(0, ob.m_wifiPassword.size()),
                      s.Tr("Optional", "Необязательно")}};
    const Row bridge[]{{s.Tr("Host", "Сервер"), ob.m_bridgeHost.view(), kDefaultBridgeHost},
                       {s.Tr("Token", "Код"), kMask.substr(0, ob.m_bridgeToken.size()),
                        s.Tr("Pairing token", "Код сопряжения")},
                       {s.Tr("Skip pairing", "Пропустить")}};
    const Row pin[]{{"PIN", kMask.substr(0, ob.m_pin.size()), s.Tr("New PIN", "Новый PIN")},
                    {s.Tr("Keep current PIN", "Оставить текущий PIN")}};
    static constexpr Row bands[]{{"EU868"}, {"US915"}, {"AS923"}, {"RU864"}};
    const Row zones[]{
        Row{s.Tr("UTC+3 Moscow", "UTC+3 Москва")}, {s.Tr("UTC+0 London", "UTC+0 Лондон")},
        {s.Tr("UTC+1 Berlin", "UTC+1 Берлин")},    {s.Tr("UTC-5 New York", "UTC-5 Нью-Йорк")},
        {s.Tr("UTC+9 Tokyo", "UTC+9 Токио")},      {"UTC+0"}};
    const std::span<const Row> pages[]{languages, wlan, bridge, pin, bands, zones};
    for (int i = 0; i < p.count; ++i)
    {
        const int h = p.h, y = p.top + i * h, mid = y + h / 2;
        const bool apRow = p.nets && i >= 2 && i < p.count - 2;
        const int index = i < 2 || apRow ? i : i - std::min(p.nets, 3);
        const int cursor = apRow ? i + p.skip : i >= 2 ? i + p.hidden : i;
        const bool focus = p.cur == cursor;
        const auto [label, value, placeholder] =
            apRow ? Row{g_networks[cursor - 2].ssid.view()} : pages[p.step][index];
        const auto font = h < 20 ? F::Small13 : h < 26 ? F::Grid14 : F::Row17;
        detail::DrawSelectionCard(c, 16, y, 288, h - 1, detail::PaletteFor(s.E72Theme()),
                                  focus ? 255 : 0);
        R::FillRoundGradV(c, 18, mid, 284, h / 2 - 3, 2, R::C565(0xB67EU), blue, focus ? 48 : 0);
        R::DrawTextVertCentered(c, 24, y, h - 2, label, ink, font, placeholder.empty() ? 230 : 60);
        if (!placeholder.empty())
        {
            const int bh = std::min(h - 3, 26), top = mid - bh / 2;
            detail::DrawBevelBox(c, 88, top, 212, bh, 3, white, white, focus ? blue : silver);
            R::DrawTextVertCentered(c, 94, y, h - 2, value.empty() ? placeholder : value,
                                    value.empty() ? silver : ink, font, 200);
        }
        else if (apRow)
        {
            const auto& ap = g_networks[cursor - 2];
            for (int j = 0; j < 4; ++j)
            {
                R::FillRect(c, 263 + 5 * j, mid + 2 - 3 * j, 3, 3 + 3 * j,
                            ap.rssiDbm >= -90 + 12 * j ? blue : silver);
            }
            R::StrokeRoundRect(c, 288, mid - 5, 7, 8, 3, ink, ap.authMode ? 255 : 0);
            R::FillRoundRect(c, 288, mid - 2, 7, 7, 3, ap.authMode ? ink : green);
        }
        else if (p.step == int(OobeStep::Language) || p.step >= int(OobeStep::LoraRegion))
        {
            R::StrokeRoundRect(c, 282, mid - 7, 13, 13, 6, focus ? blue : silver);
            R::FillRoundRect(c, 285, mid - 4, 7, 7, 3, focus ? blue : white);
        }
        detail::DrawDottedLine(c, 20, 300, y + h - 1, R::C565(0xBDF7U));
    }
}
} // namespace
void DesktopShell::ApplyPersistedSettings(const LiveSettingsSnapshot& s) noexcept
{
    const std::string_view th = s.theme.view();
    SetE72Theme((th == "silver" || th == "day" || th == "daylight")
                    ? E72ThemeId::SilverWhite
                    : ((th == "topaz") ? E72ThemeId::TopazBrown : E72ThemeId::ZodiumGraphite));
    auto& ob = m_security.m_oobe;
    auto& lk = m_security.m_lock;
    ob.m_russianLocale = (s.language.view() == "ru");
    m_launcher.SetLocale(ob.m_russianLocale ? Locale::Russian : Locale::English);
    if (s.unlockPin.size() >= 4U && s.unlockPin.size() <= 8U)
    {
        (void)lk.m_unlockPin.assign(s.unlockPin.view()), (void)ob.m_pin.assign(s.unlockPin.view());
    }
    if (s.panicPin.size() >= 4U && s.panicPin.size() <= 8U &&
        s.panicPin.view() != lk.m_unlockPin.view())
    {
        (void)lk.m_panicPin.assign(s.panicPin.view());
    }
    (void)ob.m_bridgeHost.assign(s.bridgeHost.empty() ? kDefaultBridgeHost : s.bridgeHost.view());
    (void)ob.m_bridgeSpkiPin.assign(kDefaultBridgeSpkiPin);
    (void)ob.m_bridgeToken.assign(s.bridgeToken.view());
    ob.m_wifiSsid = s.wifiSsid;
    (void)ob.m_wifiPassword.assign(s.wifiPassword.view());
    ob.m_loraRegion = static_cast<LoraRegionId>((s.loraRegion < 4U) ? s.loraRegion : 0U);
    const auto tz = std::find(kTzOffsets.begin(), kTzOffsets.end(), s.tzOffsetMinutes);
    ob.m_timezone = tz == kTzOffsets.end() ? TimezoneId::UtcPlus3Moscow
                                           : static_cast<TimezoneId>(tz - kTzOffsets.begin());
    m_liveClock.tzOffsetMinutes = s.tzOffsetMinutes;
    ob.m_completed = s.oobeCompleted;
    if (m_liveCtx != nullptr)
    {
        m_liveCtx->bridgeStatus.endpoint = ob.m_bridgeHost;
    }
    m_dirty = true;
    SyncStatusBar(m_lastNowMs);
}
void DesktopShell::StartOobe(std::uint64_t nowMs) noexcept
{
    auto& ob = m_security.m_oobe;
    g_count = 0;
    g_notice = {};
    ob.m_pin.clear();
    ob.m_completed = false;
    ob.m_step = 0U;
    ob.m_russianLocale = IsRussian();
    ob.m_cursor = ob.m_russianLocale ? 1 : 0;
    m_modalKind = MenuModalKind::None;
    m_viewMode = ShellViewMode::OobeWizard;
    m_lastNowMs = nowMs;
    m_dirty = true;
    SyncStatusBar(nowMs);
}
void DesktopShell::HandleOobeInput(const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto& ob = m_security.m_oobe;
    const auto step = static_cast<OobeStep>(ob.m_step);
    auto& cur = ob.m_cursor;
    const auto count = kRows[ob.m_step] + (step == OobeStep::Wifi ? g_count : 0);
    if (step == OobeStep::Wifi && cur == count - 2 && EditField(ob.m_wifiSsid, ev))
    {
        g_notice = {};
        return ob.m_wifiPassword.clear();
    }
    if (step == OobeStep::Bridge && cur == 0 && EditField(ob.m_bridgeHost, ev))
    {
        return ob.m_bridgeToken.clear();
    }
    if ((step == OobeStep::Wifi && cur == count - 1 && EditField(ob.m_wifiPassword, ev)) ||
        (step == OobeStep::Bridge && cur == 1 && EditField(ob.m_bridgeToken, ev)) ||
        (step == OobeStep::Pin && cur == 0 && EditField(ob.m_pin, ev, true)))
    {
        g_notice = {};
        return;
    }
    if ((ev.key == ShellKey::Backspace || ev.key == ShellKey::Back) && ob.m_step > 0)
    {
        --ob.m_step;
        cur = ob.m_step == 0 && IsRussian() ? 1 : 0;
        g_notice = {};
        return;
    }
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down || ev.key == ShellKey::Tab)
    {
        cur = (cur + (ev.key == ShellKey::Up ? count - 1 : 1)) % count;
        if (step == OobeStep::Language)
        {
            ob.m_russianLocale = cur == 1;
            SetLocale(ob.m_russianLocale ? Locale::Russian : Locale::English);
        }
        return;
    }
    if ((ev.key != ShellKey::Enter && ev.key != ShellKey::Right && ev.key != ShellKey::Back) ||
        (step == OobeStep::Wifi && !AcceptWifi(*this, ob)))
    {
        return;
    }
    if (step == OobeStep::Pin && (cur == 1 || ob.m_pin.empty()))
    {
        ob.m_pin = m_security.m_lock.m_unlockPin;
    }
    else if (step == OobeStep::Pin &&
             (ob.m_pin.size() < 4 || ob.m_pin == m_security.m_lock.m_panicPin.view()))
    {
        g_notice = Tr("Choose another PIN", "Выберите другой PIN");
        return;
    }
    if (step == OobeStep::LoraRegion)
    {
        ob.m_loraRegion = static_cast<LoraRegionId>(cur);
    }
    if (step == OobeStep::Timezone)
    {
        ob.m_timezone = static_cast<TimezoneId>(cur);
        m_liveClock.tzOffsetMinutes = kTzOffsets[cur];
        m_security.m_lock.m_unlockPin = ob.m_pin;
        ob.m_completed = true;
        NotifySettingsChanged();
        return ReturnHome();
    }
    if (step == OobeStep::Bridge)
    {
        ApplyBridge(m_liveCtx, ob);
    }
    ++ob.m_step;
    cur = 0;
    g_notice = {};
}
void DesktopShell::BuildOobeNodes(UiBuilder& b, NodeId body) const noexcept
{
    const Layout p{m_security.m_oobe.m_step, m_security.m_oobe.m_cursor};
    for (int i = 0, y = p.top; i < p.count + p.hidden; ++i)
    {
        const bool hide = i >= 2 && i < 2 + p.nets && (i < 2 + p.skip || i >= 5 + p.skip);
        auto& n =
            b.Tree().Node(b.AddAbsolute(body, UiNodeKind::ListRow, 16, y, 288, hide ? 0 : p.h));
        n.flags |= i == p.cur ? kFlagSelected : kFlagNone;
        y += n.h;
    }
    static PixelViewportCallback callback{DrawWizard, nullptr};
    callback.ctx = this;
    auto& node = b.Tree().Node(b.AddNode(body, UiNodeKind::PixelViewport));
    node.flags |= kFlagAccent;
    node.userData = &callback;
}
} // namespace gbx::apps::desktop_shell
