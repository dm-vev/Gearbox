// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
// Layer 4 — World1 Applications / GbxApplications (DesktopShell)
// DesktopShellOobe.cpp
#include "DesktopShellOobeLayout.hpp"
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
using namespace oobe_ui;
void DrawWizard(const void* ctx, api::graphics::Rgb565Canvas& c, std::int32_t, std::int32_t,
                std::int32_t, std::int32_t) noexcept
{
    const auto& s = *static_cast<const DesktopShell*>(ctx);
    const auto& ob = s.Security().m_oobe;
    const Layout p{ob.m_step, ob.m_cursor, (ob.m_step == int(OobeStep::Wifi)) ? int(g_count) : 0};
    DrawDialog(c, s, p.step, g_notice);
    DrawScrollbar(c, p);
    using Row = std::array<sv, 3>;
    static constexpr Row languages[]{{"English"}, {"Русский"}};
    const Row wlan[]{Row{s.Tr("Continue offline", "Без подключения")},
                     {s.Tr("Scan WLAN networks", "Поиск сетей WLAN")},
                     {"SSID", ob.m_wifiSsid.view(), s.Tr("Network name", "Имя сети")},
                     {s.Tr("Pass", "Пароль"), kMask.substr(0, ob.m_wifiPassword.size()),
                      s.Tr("Optional", "Необязательно")}};
    const Row bridge[]{{s.Tr("Host", "Хост"), ob.m_bridgeHost.view(), kDefaultBridgeHost},
                       {s.Tr("Token", "Код"),
                        kMask.substr(0, std::min(ob.m_bridgeToken.size(), kMask.size())),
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
    const int boxRight = 16 + p.rowW - 4;
    for (int vi = 0; vi < p.vis; ++vi)
    {
        const int cursor = p.scroll + vi;
        const int h = p.h, y = p.top + vi * h, mid = y + h / 2;
        const bool apRow = p.nets > 0 && cursor >= 2 && cursor < 2 + p.nets;
        const int index = cursor < 2 ? cursor : cursor - p.nets;
        const bool focus = p.cur == cursor;
        const auto [label, value, placeholder] =
            apRow ? Row{g_networks[cursor - 2].ssid.view()} : pages[p.step][index];
        const auto font = h >= 34 ? F::Row17 : F::Grid14;
        detail::DrawSelectionCard(c, 16, y + 1, p.rowW, h - 2, detail::PaletteFor(s.E72Theme()),
                                  focus ? 255 : 0);
        R::FillRoundGradV(c, 18, mid, p.rowW - 4, h / 2 - 3, 2, R::C565(0xB67EU), kBlue,
                          focus ? 48 : 0);
        R::DrawTextVertCentered(c, 26, y, h, label, kInk, font,
                                placeholder.empty() ? (p.rowW - 52) : 56);
        if (!placeholder.empty())
        {
            const int bx = 88, bw = boxRight - bx, bh = 22, top = mid - bh / 2;
            detail::DrawBevelBox(c, bx, top, bw, bh, 3, kWhite, kWhite, focus ? kBlue : kSilver);
            R::DrawTextVertCentered(c, bx + 6, y, h, value.empty() ? placeholder : value,
                                    value.empty() ? kSilver : kInk, font, bw - 12);
        }
        else if (apRow)
        {
            const auto& ap = g_networks[cursor - 2];
            const int sigX = boxRight - 36;
            for (int j = 0; j < 4; ++j)
            {
                R::FillRect(c, sigX + 5 * j, mid + 3 - 3 * j, 3, 3 + 3 * j,
                            ap.rssiDbm >= -90 + 12 * j ? kBlue : kSilver);
            }
            const int lockX = boxRight - 11;
            R::StrokeRoundRect(c, lockX, mid - 5, 7, 8, 3, kInk, ap.authMode ? 255 : 0);
            R::FillRoundRect(c, lockX, mid - 2, 7, 7, 3, ap.authMode ? kInk : kGreen);
        }
        else if (p.step == int(OobeStep::Language) || p.step >= int(OobeStep::LoraRegion))
        {
            const int rx = boxRight - 18;
            R::StrokeRoundRect(c, rx, mid - 7, 13, 13, 6, focus ? kBlue : kSilver);
            R::FillRoundRect(c, rx + 3, mid - 4, 7, 7, 3, focus ? kBlue : kWhite);
        }
        if (vi + 1 < p.vis)
        {
            detail::DrawDottedLine(c, 22, 16 + p.rowW - 6, y + h - 1, R::C565(0xBDF7U));
        }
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
    const Layout p{m_security.m_oobe.m_step, m_security.m_oobe.m_cursor,
                   (m_security.m_oobe.m_step == int(OobeStep::Wifi)) ? int(g_count) : 0};
    for (int i = 0; i < p.total; ++i)
    {
        const bool vis = (i >= p.scroll && i < p.scroll + p.vis);
        const int y = vis ? (p.top + (i - p.scroll) * p.h) : 0;
        auto& n =
            b.Tree().Node(b.AddAbsolute(body, UiNodeKind::ListRow, 16, y, p.rowW, vis ? p.h : 0));
        n.flags |= (i == p.cur) ? kFlagSelected : kFlagNone;
    }
    static PixelViewportCallback callback{DrawWizard, nullptr};
    callback.ctx = this;
    auto& node = b.Tree().Node(b.AddNode(body, UiNodeKind::PixelViewport));
    node.flags |= kFlagAccent;
    node.userData = &callback;
}
} // namespace gbx::apps::desktop_shell
