// Gearbox6 OS — live Wi-Fi and Telegram account controls.
#include "TDeckBridgeControlParse.hpp"
#include "TDeckShellBridge.hpp"
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#endif
namespace gbx::system_image
{
namespace ds = apps::desktop_shell;
bool TDeckShellBridge::HookScanWifiNetworks(void* ctx, ds::LiveWifiScanEntry* outEntries,
                                            std::size_t maxEntries, std::size_t& outCount) noexcept
{
    outCount = 0U;
    auto* self = static_cast<TDeckShellBridge*>(ctx);
    auto* radio = (self != nullptr) ? self->m_deps.services.WifiBlobBridge() : nullptr;
    if (radio == nullptr || outEntries == nullptr || maxEntries == 0U)
        return false;
    std::array<hardware::realizations::WifiScanApRecord, 16U> recs{};
    const std::size_t cap = (maxEntries < recs.size()) ? maxEntries : recs.size();
    std::size_t found = 0U;
    const auto st = radio->ScanNearbyNetworks(std::span{recs.data(), cap}, found);
#if defined(__XTENSA__)
    bootloader::TextBuffer<48> msg{st.is_ok() ? "[OS] WiFi scan ok n=" : "[OS] WiFi scan fail rc="};
    msg.AppendUint(st.is_ok() ? static_cast<bootloader::u32>(found)
                              : static_cast<bootloader::u32>(st.code()));
    bootloader::esp32s3::HardwareBringup::Instance().LogLine(msg.View());
#endif
    if (!st.is_ok())
        return false;
    for (std::size_t i = 0U; i < found; ++i)
    {
        auto& dst = outEntries[i];
        dst.ssid.clear(), (void)dst.ssid.assign({recs[i].ssid.data(), recs[i].ssidLength});
        dst.rssiDbm = recs[i].rssiDbm, dst.channel = recs[i].channel,
        dst.authMode = recs[i].authMode;
    }
    return outCount = found, true;
}
bool TDeckShellBridge::HookConnectWifi(void* ctx, std::string_view ssid,
                                       std::string_view password) noexcept
{
    auto* self = static_cast<TDeckShellBridge*>(ctx);
    if (self == nullptr || ssid.empty())
        return false;
    if (self->m_deps.wifi != nullptr)
        return self->m_deps.wifi->ConfigureWifi(ssid, password).is_ok() &&
               self->m_deps.wifi->Start(self->m_lastNowMs).is_ok();
    auto* radio = self->m_deps.services.WifiBlobBridge();
    if (radio == nullptr)
        return false;
    if (!radio->IsInitialized() &&
        !radio->Initialize(hardware::realizations::BuildDefaultWifiInitConfig()).is_ok())
        return false;
    return radio->StartSta(ssid, password).is_ok();
}
bool TDeckShellBridge::HookTelegramAuthAction(void* ctx, std::uint8_t action,
                                              std::string_view arg) noexcept
{
    auto* self = static_cast<TDeckShellBridge*>(ctx);
    if (self == nullptr)
        return false;
    std::array<char, 160U> buf{};
    const std::string_view req = detail::BuildTelegramAuthRequest(action, arg, buf);
    return !req.empty() && self->m_deps.bridgeSync.SendControlJson(req, self->m_lastNowMs).is_ok();
}
} // namespace gbx::system_image
