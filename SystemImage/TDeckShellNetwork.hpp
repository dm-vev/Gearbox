// Layer: System Image. Single outstanding diagnostic operation, owned by the PSRAM shell bridge.
#pragma once
#include "TDeckShellBridge.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::system_image
{
class NetShellPort final : public apps::shell::IShellNetPort
{
    using Result = foundation::Expected<std::size_t>;
    using Ip = api::networking::Ipv4Address;
    using Bytes = std::span<const std::uint8_t>;
    using Output = std::span<char>;
    enum class Operation
    {
        Ping,
        Dns,
        Http
    };
    enum class Phase
    {
        Idle,
        Resolve,
        WaitDns,
        Send,
        WaitEcho,
        Handshake,
        Response,
        Done
    };

public:
    explicit NetShellPort(ShellBridgeDeps& deps) noexcept
        : m_deps(deps)
    {
    }
    ~NetShellPort() noexcept override { Cancel(); }
    Result Ping(std::string_view host, Output out) noexcept override;
    Result ResolveDns(std::string_view host, Output out) noexcept override;
    Result HttpGet(std::string_view url, Output out) noexcept override;
    Result WifiCommand(std::string_view sub, std::string_view arg, Output out) noexcept override;
    Result Query(std::string_view cmd, Output out) noexcept override;
    bool Pending() const noexcept override { return m_phase != Phase::Idle; }
    Result Poll(Output out) noexcept override;
    void Cancel() noexcept override;
    void Tick(std::uint64_t now) noexcept;
    bool Receive(const api::networking::Ipv4Header& ip, Bytes payload, std::uint64_t now) noexcept;
    void LinkLost() noexcept;

private:
    Result Begin(Operation op, std::string_view host, Output out) noexcept;
    void Finish(foundation::Status status) noexcept;
    bool Online() const noexcept;
    [[nodiscard]] foundation::Status ParseUrl(std::string_view url) noexcept;
    [[nodiscard]] foundation::Status SendQuery(std::uint64_t now) noexcept;
    [[nodiscard]] foundation::Status SendProbe(std::uint64_t now) noexcept;
    void ReceiveDns(Bytes data) noexcept;
    void ReceiveHttp(Bytes data, std::uint64_t now) noexcept;
    void ReadHttp(std::uint64_t now) noexcept;
    void CloseHttp(std::uint64_t now) noexcept;
    void WriteProcesses(foundation::BufferWriter& writer) const noexcept;
    ShellBridgeDeps& m_deps;
    TDeckWifiLinkPump* m_link{};
    api::networking::BareMetalTcpConnection m_tcp{};
    std::array<std::uint8_t, 1536> m_tcpRx{};
    std::array<char, 256> m_result{};
    foundation::StaticString<96> m_host{}, m_path{}, m_authority{};
    Ip m_remote{}, m_local{}, m_dns{};
    std::uint64_t m_deadline{}, m_sent{}, m_retry{};
    std::uint16_t m_sequence{}, m_port{}, m_httpPort{};
    std::size_t m_length{};
    foundation::Status m_status{};
    Operation m_op{};
    Phase m_phase{};
};
} // namespace gbx::system_image
