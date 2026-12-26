/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   PrioritySpiBusArbiter.hpp
 *
 * Priority-inheriting shared SPI bus arbiter multiplexing up to kMaxClients
 * peripherals over one physical ISpiBus with CS mutual exclusion, async DMA
 * ownership, and cooperative yield signaling. Zero heap allocation; spinlock-guarded.
 */
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"

namespace gbx::hardware::controllers
{

/// @brief Per-client contention, throughput, priority-boost, and error telemetry.
struct SpiArbiterClientStatistics
{
    std::string_view client_name{};
    abstract::SpiBusClientPriority configured_priority{
        abstract::SpiBusClientPriority::NormalDisplay};
    std::uint64_t lock_acquisitions{0};
    std::uint64_t contention_waits{0};
    std::uint64_t transactions_completed{0};
    std::uint64_t async_dma_transactions{0};
    std::uint64_t bytes_transmitted{0};
    std::uint64_t bytes_received{0};
    std::uint32_t priority_boosts_received{0};
    std::uint32_t cooperative_yields_performed{0};
    std::uint32_t transfer_errors{0};
};

/// @brief Optional kernel scheduler hook enabling thread-level priority inheritance.
class ISpiPriorityInheritanceHook
{
public:
    virtual ~ISpiPriorityInheritanceHook() = default;

    [[nodiscard]] virtual std::uint64_t current_execution_token() const noexcept = 0;
    virtual void boost_holder_priority(std::uint64_t holder_token,
                                       abstract::SpiBusClientPriority waiter_priority) noexcept = 0;
    virtual void restore_holder_priority(std::uint64_t holder_token) noexcept = 0;
    virtual void yield_or_wait_for_bus(foundation::Duration max_wait) noexcept = 0;
};

/// @brief Shared SPI bus arbiter with CS mutual exclusion and priority-inheritance hooks.
class PrioritySpiBusArbiter
{
public:
    static constexpr std::size_t kMaxClients = 8;
    static constexpr std::size_t kNoOwnerSlot = 0xFFU;

    explicit PrioritySpiBusArbiter(abstract::ISpiBus& physical_bus,
                                   ISpiPriorityInheritanceHook* pi_hook = nullptr) noexcept
        : physical_bus_(physical_bus)
        , pi_hook_(pi_hook)
    {
    }

    PrioritySpiBusArbiter(const PrioritySpiBusArbiter&) = delete;
    PrioritySpiBusArbiter& operator=(const PrioritySpiBusArbiter&) = delete;

    // Registers a client slot and immediately drives its CS pin to the inactive level so
    // uninitialized peers on the shared SPI bus cannot corrupt early SD or LoRa commands.
    [[nodiscard]] foundation::Expected<std::size_t>
    register_client(std::string_view client_name, abstract::IGpioPin& chip_select_pin,
                    const abstract::SpiChannelConfiguration& initial_config) noexcept;

    // Ensures every registered chip-select pin is configured as push-pull output and deasserted.
    [[nodiscard]] foundation::Status deassert_all_chip_selects() noexcept;

    [[nodiscard]] foundation::Status acquire_client_lock(std::size_t client_slot,
                                                         foundation::Duration timeout) noexcept;
    void release_client_lock(std::size_t client_slot) noexcept;

    [[nodiscard]] foundation::Status
    update_client_configuration(std::size_t client_slot,
                                const abstract::SpiChannelConfiguration& config) noexcept;
    [[nodiscard]] abstract::SpiChannelConfiguration
    client_configuration(std::size_t client_slot) const noexcept;

    // Non-blocking lock-free check callable between 512-byte SD blocks or display scanline bands.
    [[nodiscard]] bool has_higher_priority_waiter(std::size_t holder_slot) const noexcept;
    void record_cooperative_yield(std::size_t holder_slot) noexcept;

    [[nodiscard]] foundation::Status
    execute_client_transfer(std::size_t client_slot,
                            const abstract::SpiBusTransaction& transaction) noexcept;

    [[nodiscard]] foundation::Status submit_client_async_transfer(
        std::size_t client_slot, const abstract::SpiBusTransaction& transaction,
        abstract::SpiAsyncCompletionCallback callback, void* callback_context) noexcept;

    [[nodiscard]] foundation::Status
    wait_client_async_complete(std::size_t client_slot, foundation::Duration timeout) noexcept;

    [[nodiscard]] foundation::Status
    pulse_unselected_clocks_locked(std::size_t client_slot, std::size_t byte_count,
                                   std::uint32_t clock_hz) noexcept;

    [[nodiscard]] std::size_t registered_client_count() const noexcept { return client_count_; }
    [[nodiscard]] SpiArbiterClientStatistics
    client_statistics(std::size_t client_slot) const noexcept;
    [[nodiscard]] abstract::ISpiBus& physical_bus() noexcept { return physical_bus_; }

private:
    struct ClientSlot
    {
        abstract::IGpioPin* chip_select_pin{nullptr};
        abstract::SpiChannelConfiguration config{};
        SpiArbiterClientStatistics stats{};
        bool registered{false};
    };

    static void on_internal_dma_complete(void* raw_arbiter, foundation::Status status,
                                         std::size_t bytes_transferred) noexcept;

    abstract::ISpiBus& physical_bus_;
    ISpiPriorityInheritanceHook* pi_hook_{nullptr};
    mutable foundation::InterruptSafeSpinLock arbiter_lock_{};
    std::array<ClientSlot, kMaxClients> clients_{};
    std::size_t client_count_{0};

    std::size_t owner_slot_{kNoOwnerSlot};
    std::uint32_t owner_recursion_depth_{0};
    std::uint64_t owner_execution_token_{0};
    abstract::SpiBusClientPriority owner_effective_priority_{
        abstract::SpiBusClientPriority::BackgroundStorage};
    bool owner_priority_boosted_{false};

    std::atomic<bool> async_dma_in_flight_{false};
    abstract::SpiAsyncCompletionCallback pending_user_callback_{nullptr};
    void* pending_user_context_{nullptr};
    std::array<std::uint16_t, 4> waiting_count_by_priority_{};
    std::atomic<std::uint8_t> highest_waiting_priority_raw_{0};
};

/// @brief Scoped ISpiDeviceChannel handle bound to one slot on PrioritySpiBusArbiter.
class ArbitratedSpiDeviceChannel final : public abstract::ISpiDeviceChannel
{
public:
    ArbitratedSpiDeviceChannel(PrioritySpiBusArbiter& arbiter, abstract::IGpioPin& chip_select_pin,
                               const abstract::SpiChannelConfiguration& initial_config,
                               std::string_view client_name) noexcept
        : arbiter_(arbiter)
        , chip_select_pin_(chip_select_pin)
        , initial_config_(initial_config)
        , client_name_(client_name)
    {
    }

    [[nodiscard]] foundation::Status attach() noexcept
    {
        if (attached_)
        {
            return foundation::Status::ok();
        }
        auto slot_or_err =
            arbiter_.register_client(client_name_, chip_select_pin_, initial_config_);
        if (!slot_or_err.has_value())
        {
            return slot_or_err.error();
        }
        slot_index_ = slot_or_err.value();
        attached_ = true;
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status
    configure_channel(const abstract::SpiChannelConfiguration& config) noexcept override
    {
        initial_config_ = config;
        if (!attached_)
        {
            return foundation::Status::ok();
        }
        return arbiter_.update_client_configuration(slot_index_, config);
    }

    [[nodiscard]] abstract::SpiChannelConfiguration channel_configuration() const noexcept override
    {
        return attached_ ? arbiter_.client_configuration(slot_index_) : initial_config_;
    }

    [[nodiscard]] foundation::Status lock_bus() noexcept override
    {
        return lock_bus_with_timeout(foundation::Duration::infinite());
    }

    [[nodiscard]] foundation::Status
    lock_bus_with_timeout(foundation::Duration timeout) noexcept override
    {
        if (!attached_)
        {
            const auto status = attach();
            if (!status.is_ok())
            {
                return status;
            }
        }
        return arbiter_.acquire_client_lock(slot_index_, timeout);
    }

    void unlock_bus() noexcept override
    {
        if (attached_)
        {
            arbiter_.release_client_lock(slot_index_);
        }
    }

    [[nodiscard]] bool higher_priority_waiter_pending() const noexcept override
    {
        return attached_ && arbiter_.has_higher_priority_waiter(slot_index_);
    }

    [[nodiscard]] foundation::Status
    transfer(const abstract::SpiBusTransaction& transaction) noexcept override
    {
        if (!attached_)
        {
            return foundation::StatusCode::InvalidState;
        }
        return arbiter_.execute_client_transfer(slot_index_, transaction);
    }

    [[nodiscard]] foundation::Status transfer_async(const abstract::SpiBusTransaction& transaction,
                                                    abstract::SpiAsyncCompletionCallback callback,
                                                    void* callback_context) noexcept override
    {
        if (!attached_)
        {
            return foundation::StatusCode::InvalidState;
        }
        return arbiter_.submit_client_async_transfer(slot_index_, transaction, callback,
                                                     callback_context);
    }

    [[nodiscard]] foundation::Status
    wait_async_complete(foundation::Duration timeout) noexcept override
    {
        if (!attached_)
        {
            return foundation::StatusCode::InvalidState;
        }
        return arbiter_.wait_client_async_complete(slot_index_, timeout);
    }

    [[nodiscard]] foundation::Status
    pulse_unselected_clocks(std::size_t byte_count, std::uint32_t clock_hz) noexcept override
    {
        if (!attached_)
        {
            return foundation::StatusCode::InvalidState;
        }
        return arbiter_.pulse_unselected_clocks_locked(slot_index_, byte_count, clock_hz);
    }

    [[nodiscard]] SpiArbiterClientStatistics statistics() const noexcept
    {
        return attached_ ? arbiter_.client_statistics(slot_index_) : SpiArbiterClientStatistics{};
    }

private:
    PrioritySpiBusArbiter& arbiter_;
    abstract::IGpioPin& chip_select_pin_;
    abstract::SpiChannelConfiguration initial_config_{};
    std::string_view client_name_{};
    std::size_t slot_index_{PrioritySpiBusArbiter::kNoOwnerSlot};
    bool attached_{false};
};

} // namespace gbx::hardware::controllers
