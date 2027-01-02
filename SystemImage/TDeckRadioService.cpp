// Layer: System Image — single-owner SX1262 service and bounded TX recovery.
#include "TDeckRadioAudioPump.hpp"

namespace gbx::system_image
{
namespace fnd = foundation;
namespace rf = hardware::realizations;

fnd::Status TDeckRadioAudioPump::ResumeRadio(RadioMode mode) noexcept
{
    fnd::Status st;
    switch (mode)
    {
    case RadioMode::ColdSleep:
    case RadioMode::WarmSleep:
        st = m_sx1262.EnterSleep(mode == RadioMode::WarmSleep);
        break;
    case RadioMode::RxDutyCycle:
        st = m_sx1262.StartRxDutyCycle(1024, 30720);
        break;
    default:
        st = m_sx1262.StartRxContinuous(mode == RadioMode::BoostedRx);
        break;
    }
    if (st.is_ok())
    {
        m_mode = mode;
        m_phase = RadioPhase::Idle;
        m_irqFailures = 0;
    }
    return st;
}

void TDeckRadioAudioPump::RecoverRadio(std::uint64_t nowMs) noexcept
{
    ++m_radioErrors;
    m_phase = RadioPhase::Recover;
    m_deadlineMs = nowMs + 100;
    m_radioInitialized = false;
}

fnd::Status TDeckRadioAudioPump::SubmitFrame(std::span<const std::uint8_t> wire,
                                             std::uint32_t airMs, std::uint64_t nowMs) noexcept
{
    if (m_phase == RadioPhase::Clear)
    {
        // SX1262 timeout ticks are 1/64 ms. Allow for ramp and scheduler jitter.
        const auto timeout = airMs + 100U;
        if (timeout > rf::Esp32S3Sx1262Driver::kMaxTimeoutSteps / 64U)
            return fnd::StatusCode::OutOfRange;
        if (auto st = m_sx1262.TransmitFrame(wire, timeout * 64U); !st.is_ok())
            return st;
        m_phase = RadioPhase::Tx;
        m_deadlineMs = nowMs + timeout + 50;
        m_backoff = 0;
        ++m_loraTxFrames;
        return fnd::Status::ok();
    }
    if (m_phase == RadioPhase::Idle && nowMs >= m_nextCadMs)
    {
        if (auto st = m_sx1262.StartCad(); !st.is_ok())
            return st;
        m_phase = RadioPhase::Cad;
        m_deadlineMs = nowMs + 250;
    }
    return fnd::StatusCode::WouldBlock;
}

bool TDeckRadioAudioPump::ServiceIrq(std::uint64_t nowMs) noexcept
{
    std::array<std::uint8_t, rf::Esp32S3Sx1262Driver::kMaxPayloadBytes> bytes{};
    const bool pending = m_phase == RadioPhase::Tx || m_phase == RadioPhase::Cad;
    const auto irq = m_sx1262.PollDio1Irq(bytes, pending && nowMs >= m_deadlineMs);
    if (!irq)
    {
        ++m_loraRxErrors;
        if (++m_irqFailures >= 3 || (pending && nowMs >= m_deadlineMs))
            RecoverRadio(nowMs);
        return false;
    }
    m_irqFailures = 0;
    if (irq->crcError || irq->headerError)
        ++m_loraRxErrors;
    else if (irq->rxBytes)
    {
        const auto st = m_loraPipe.Transmit(
            m_rfBridgeEndpoint, m_services.Mesh().CurrentRfParams(), {bytes.data(), irq->rxBytes},
            irq->packetStatus.rssiPktDbm, irq->packetStatus.snrQuarterDb);
        if (st.is_ok())
            ++m_loraRxFrames;
        else
            ++m_loraRxErrors;
    }
    if (m_phase == RadioPhase::Cad && irq->cadDone && !irq->timeout &&
        m_targetMode.load() != RadioMode::ColdSleep)
    {
        if (!irq->cadDetected)
        {
            m_phase = RadioPhase::Clear;
            return true;
        }
        if (m_backoff < 6)
            ++m_backoff;
        m_nextCadMs = nowMs + (25ULL << m_backoff);
    }
    else if (pending && !irq->timeout && !(m_phase == RadioPhase::Tx && irq->txDone) &&
             !(m_phase == RadioPhase::Cad && irq->cadDone))
    {
        if (nowMs >= m_deadlineMs)
            RecoverRadio(nowMs);
        return false;
    }
    if (irq->timeout)
        ++m_radioErrors;
    if (pending || irq->timeout || (irq->rawIrqFlags && m_mode == RadioMode::RxDutyCycle))
    {
        if (!ResumeRadio(m_targetMode.load()).is_ok())
        {
            RecoverRadio(nowMs);
            return false;
        }
    }
    return true;
}

void TDeckRadioAudioPump::PumpRadio(std::uint64_t nowMs) noexcept
{
    if (!m_radioLock.try_lock())
        return;
    const auto guard = fnd::make_scope_guard([this]() noexcept { m_radioLock.unlock(); });
    const auto target = m_targetMode.load();
    if (m_phase == RadioPhase::Recover && nowMs >= m_deadlineMs)
    {
        const auto profile = m_sx1262.ActiveProfile();
        m_radioInitialized = m_sx1262.Initialize(profile).is_ok() && ResumeRadio(target).is_ok();
        if (!m_radioInitialized)
            RecoverRadio(nowMs);
    }
    if (!m_radioInitialized || m_rfBridgeEndpoint == 0xFFU)
        return;
    if (m_sx1262.State() != rf::Sx1262RadioState::Sleep && !ServiceIrq(nowMs))
        return;
    if (m_phase == RadioPhase::Idle && m_mode != target && !ResumeRadio(target).is_ok())
        return RecoverRadio(nowMs);
    if (target == RadioMode::ColdSleep && m_phase == RadioPhase::Idle)
        return;
    // The daemon owns the frame until SetTx succeeds. No destructive pipe dequeue.
    const auto send = [](void* ctx, std::span<const std::uint8_t> data, std::uint32_t airMs,
                         std::uint64_t now) noexcept
    { return static_cast<TDeckRadioAudioPump*>(ctx)->SubmitFrame(data, airMs, now); };
    const auto st = m_services.Mesh().Pump(nowMs, {this, send});
    if (!st.is_ok() && st.code() != fnd::StatusCode::WouldBlock &&
        st != api::mesh_radio::make_mesh_radio_status(
                  api::mesh_radio::MeshRadioError::DutyCycleExhausted))
        RecoverRadio(nowMs);
    else if (m_phase == RadioPhase::Clear && !ResumeRadio(target).is_ok())
        RecoverRadio(nowMs);
}
} // namespace gbx::system_image
