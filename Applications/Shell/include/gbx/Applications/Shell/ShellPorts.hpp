// Layer: Applications. Ports for the live command runner.
#pragma once
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include <span>
#include <string_view>

namespace gbx::apps::shell
{
class IShellVfsPort
{
public:
    virtual ~IShellVfsPort() noexcept = default;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ListDirFormatted(std::string_view absPath, std::span<char> outText) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadFile(std::string_view absPath, std::span<char> outText) noexcept = 0;

    [[nodiscard]] virtual foundation::Status WriteFile(std::string_view absPath,
                                                       std::string_view text) noexcept = 0;

    [[nodiscard]] virtual foundation::Status Touch(std::string_view path) noexcept = 0;
    [[nodiscard]] virtual foundation::Status MakeDir(std::string_view absPath) noexcept = 0;
    [[nodiscard]] virtual foundation::Status Remove(std::string_view absPath) noexcept = 0;
    [[nodiscard]] virtual foundation::Status Move(std::string_view srcAbs,
                                                  std::string_view dstAbs) noexcept = 0;
    [[nodiscard]] virtual bool IsDirectory(std::string_view absPath) const noexcept = 0;
};

/// @brief Portable network utility port backing shell `ping`, `wifi`, `dns`, and `http`.
class IShellNetPort
{
public:
    virtual ~IShellNetPort() noexcept = default;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    Ping(std::string_view host, std::span<char> outText) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    WifiCommand(std::string_view subCmd, std::string_view arg,
                std::span<char> outText) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ResolveDns(std::string_view host, std::span<char> outText) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    HttpGet(std::string_view url, std::span<char> outText) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t> Query(std::string_view,
                                                                  std::span<char>) noexcept
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }
    // WouldBlock means the request was accepted. Exactly one result can be pending.
    [[nodiscard]] virtual bool Pending() const noexcept { return false; }
    [[nodiscard]] virtual foundation::Expected<std::size_t> Poll(std::span<char>) noexcept
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    virtual void Cancel() noexcept {}
};
} // namespace gbx::apps::shell
