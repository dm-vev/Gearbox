/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   SharedI2cDeviceChannel.hpp
 *
 * Per-device I2C channel adapter binding a mutable 7-bit target address onto a
 * shared II2cBus with register8 and big-endian register16 framing helpers.
 * Zero heap allocation; non-ISR context.
 */
#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"

namespace gbx::hardware::controllers
{

/// @brief II2cDeviceChannel adapter binding a 7-bit address onto a shared II2cBus.
class SharedI2cDeviceChannel final : public abstract::II2cDeviceChannel
{
public:
    SharedI2cDeviceChannel(
        abstract::II2cBus& bus, std::uint8_t initial_address_7bit,
        foundation::Duration default_timeout = foundation::Duration::from_milliseconds(25)) noexcept
        : bus_(bus)
        , address_7bit_(initial_address_7bit)
        , timeout_(default_timeout)
    {
    }

    [[nodiscard]] std::uint8_t device_address_7bit() const noexcept override
    {
        return address_7bit_;
    }
    void set_device_address_7bit(std::uint8_t address_7bit) noexcept override
    {
        address_7bit_ = address_7bit;
    }

    [[nodiscard]] foundation::Status probe() noexcept override
    {
        return bus_.probe_device(address_7bit_, timeout_);
    }

    [[nodiscard]] foundation::Status recover_bus() noexcept override
    {
        return bus_.recover_hung_bus_9clock();
    }

    [[nodiscard]] foundation::Status
    write_read(std::span<const std::uint8_t> write_bytes,
               std::span<std::uint8_t> read_bytes) noexcept override
    {
        return bus_.write_read_7bit(address_7bit_, write_bytes, read_bytes, timeout_);
    }

    [[nodiscard]] foundation::Status write_register8(std::uint8_t reg,
                                                     std::uint8_t value) noexcept override
    {
        const std::array<std::uint8_t, 2> tx{reg, value};
        return bus_.write_read_7bit(address_7bit_, tx, {}, timeout_);
    }

    [[nodiscard]] foundation::Expected<std::uint8_t>
    read_register8(std::uint8_t reg) noexcept override
    {
        const std::array<std::uint8_t, 1> tx{reg};
        std::array<std::uint8_t, 1> rx{0};
        const auto status = bus_.write_read_7bit(address_7bit_, tx, rx, timeout_);
        if (!status.is_ok())
        {
            return foundation::unexpected(status);
        }
        return rx[0];
    }

    [[nodiscard]] foundation::Status
    write_register16_be(std::uint16_t reg, std::span<const std::uint8_t> payload) noexcept override
    {
        const std::array<std::uint8_t, 2> prefix{
            static_cast<std::uint8_t>((reg >> 8U) & 0xFFU),
            static_cast<std::uint8_t>(reg & 0xFFU),
        };
        return bus_.write_prefix_and_payload_7bit(address_7bit_, prefix, payload, timeout_);
    }

    [[nodiscard]] foundation::Status
    read_register16_be(std::uint16_t reg, std::span<std::uint8_t> out_bytes) noexcept override
    {
        const std::array<std::uint8_t, 2> prefix{
            static_cast<std::uint8_t>((reg >> 8U) & 0xFFU),
            static_cast<std::uint8_t>(reg & 0xFFU),
        };
        return bus_.write_read_7bit(address_7bit_, prefix, out_bytes, timeout_);
    }

private:
    abstract::II2cBus& bus_;
    std::uint8_t address_7bit_{0};
    foundation::Duration timeout_{foundation::Duration::from_milliseconds(25)};
};

} // namespace gbx::hardware::controllers
