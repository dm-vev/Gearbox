// Gearbox6 OS — Telegram account control shares the authenticated, sequenced bridge stream.
#include "TDeckBridgeControlParse.hpp"
#include "TDeckBridgeSyncPump.hpp"
namespace gbx::system_image
{
namespace fnd = foundation;
namespace net = api::networking;
fnd::Status TDeckBridgeSyncPump::ConfigureSpkiPin(std::string_view base64Pin) noexcept
{
    net::SpkiSha256Digest pin{};
    if (!DecodeSpkiPinBase64(base64Pin, pin))
    {
        return fnd::StatusCode::MalformedPayload;
    }
    m_pinValidator.Clear();
    const auto st = m_pinValidator.AddPin(pin, false);
    m_pinValidator.SetRequireClockSync(false);
    return st;
}

fnd::Status TDeckBridgeSyncPump::SendControlJson(std::string_view json, std::uint64_t) noexcept
{
    if (!m_auth || !HasAuthToken())
        return fnd::StatusCode::DeviceOffline;
    if (!m_control.empty())
        return fnd::StatusCode::Busy;
    if (json.empty() || !m_control.assign(json))
        return fnd::StatusCode::InvalidArgument;
    return fnd::Status::ok();
}
void TDeckBridgeSyncPump::RequestSyncNow() noexcept
{
    RequestSync();
    (void)SendControlJson(detail::BuildTelegramAuthRequest(0, {}, {}), m_nowMs);
}
fnd::Status TDeckBridgeSyncPump::SendControl(std::uint64_t nowMs) noexcept
{
    m_pending = {"auth_control", bridge::Type::OutboxAck, m_nextSeqId++};
    const auto json = m_control.view();
    return Send(api::companion::BridgeFrameCodec::Encode(
                    bridge::Type::OutboxPush, m_pending.sequence,
                    {reinterpret_cast<const std::uint8_t*>(json.data()), json.size()}, TxFrame()),
                nowMs);
}
fnd::Status TDeckBridgeSyncPump::AcceptControl(bridge::Bytes payload) noexcept
{
    const auto json =
        std::string_view{reinterpret_cast<const char*>(payload.data()), payload.size()};
    const auto op = detail::ExtractJsonString(m_control.view(), "\"op\"");
    if (!m_auth || op.empty() || detail::ExtractJsonString(json, "\"op\"") != op)
        return fnd::StatusCode::ProtocolError;
    bool matched{};
    if (detail::ParseTelegramAuthAck(payload, *m_auth, matched))
        m_pull = 0;
    if (!matched)
        return fnd::StatusCode::ProtocolError;
    m_control.clear();
    m_pending = {};
    return fnd::Status::ok();
}
} // namespace gbx::system_image
