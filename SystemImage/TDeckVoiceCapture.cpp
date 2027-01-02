/* Gearbox6 OS — TDeckVoiceCapture.cpp */
#include "TDeckRadioAudioPump.hpp"
namespace gbx::system_image
{
namespace fnd = gbx::foundation;
fnd::Status TDeckRadioAudioPump::StartRecording(std::string_view outputPath) noexcept
{
    if (m_recording || m_playing)
        return fnd::StatusCode::Busy;
    constexpr std::string_view dir = "/sd/recordings/";
    if (!outputPath.starts_with(dir) || outputPath.size() <= dir.size() + 4 ||
        outputPath.find_first_of("/\\", dir.size()) != outputPath.npos ||
        !outputPath.ends_with(".wav") || !m_recPath.assign(outputPath))
        return fnd::StatusCode::InvalidArgument;
    if (!m_audioRxInitialized)
    {
        return fnd::StatusCode::DeviceOffline;
    }
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    auto& vfs = m_storageClock.Vfs();
    if (const auto mkdir = vfs.Mkdir("/sd/recordings", caller);
        !mkdir.is_ok() && mkdir.code() != fnd::StatusCode::AlreadyExists)
        return mkdir;
    const auto fd = m_storageClock.Vfs().Open(
        outputPath, GBX_OPEN_WRITE | GBX_OPEN_CREATE | GBX_OPEN_EXCLUSIVE, caller);
    if (!fd.has_value())
    {
        return fd.error();
    }
    m_recFd = fd.value();
    m_recordStatus = {};
    m_lastRmsLevel = 0U;
    if (auto st = m_audioIn.configure_stream({kDefaultRecordRateHz, 1U, 16U}); !st.is_ok())
    {
        FailRecording(st);
        return st;
    }
    if (auto st = m_audioIn.initialize(); !st.is_ok())
    {
        FailRecording(st);
        return st;
    }
    if (m_mic.write)
    {
        if (auto st = m_mic.Start(); !st.is_ok())
        {
            FailRecording(st);
            return st;
        }
    }
    if (const auto st =
            m_wavWriter.Begin({this, &HookWavWriteAt, &HookWavSync}, kDefaultRecordRateHz, 1U);
        !st.is_ok())
    {
        FailRecording(st);
        return st;
    }
    m_recording = true;
    m_services.SetAudioActive(true);
    m_lastRecCheckpointMs = 0ULL;
    m_rxWaitSinceMs = 0;
    return fnd::Status::ok();
}

fnd::Status TDeckRadioAudioPump::StopRecording() noexcept
{
    if (!m_recording)
    {
        return m_recordStatus;
    }
    if (!m_wavWriter.DataBytesWritten())
    {
        FailRecording(fnd::StatusCode::DeviceOffline);
        return m_recordStatus;
    }
    const auto st = m_wavWriter.Finalize();
    if (!st.is_ok())
        FailRecording(st);
    else
    {
        m_recordStatus = StopMicrophone();
        CloseRecordingFile();
    }
    return m_recordStatus;
}

fnd::Status TDeckRadioAudioPump::StopMicrophone() noexcept
{
    const auto adc = m_mic.write ? m_mic.Stop() : fnd::Status::ok();
    const auto dma = m_audioIn.Shutdown();
    return adc.is_ok() ? dma : adc;
}

void TDeckRadioAudioPump::FailRecording(fnd::Status error) noexcept
{
    const auto stop = StopMicrophone();
    m_recordStatus = error.is_ok() ? stop : error;
    CloseRecordingFile();
    // Only remove the file created exclusively by this capture.
    (void)m_storageClock.Vfs().Unlink(m_recPath.view(), VfsStorageFileAdapter::SystemCaller());
}

fnd::Status TDeckRadioAudioPump::HookWavWriteAt(void* ctx, std::uint64_t offset,
                                                std::span<const std::uint8_t> data) noexcept
{
    auto* self = static_cast<TDeckRadioAudioPump*>(ctx);
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto written =
        self->m_storageClock.Vfs().Write(self->m_recFd, caller.processId, offset, data);
    if (!written)
        return written.error();
    return *written == data.size() ? fnd::Status::ok()
                                   : fnd::Status{fnd::StatusCode::InputOutputError};
}

fnd::Status TDeckRadioAudioPump::HookWavSync(void* ctx) noexcept
{
    auto* self = static_cast<TDeckRadioAudioPump*>(ctx);
    return self->m_storageClock.Vfs().Sync(self->m_recFd,
                                           VfsStorageFileAdapter::SystemCaller().processId);
}

void TDeckRadioAudioPump::PumpAudioRecording(std::uint64_t nowMs) noexcept
{
    auto* scratch = m_psramWorkspace.audioStreamScratch.data() + kPcmScratchOffset;
    // A full 64 ms mono slot per tick, sharing playback scratch while stopped.
    std::span<std::int16_t> rxPcm{reinterpret_cast<std::int16_t*>(scratch), 1024};
    const auto got = m_audioIn.read_samples(rxPcm);
    if (!got)
        return FailRecording(got.error());
    if (got.value() == 0U)
    {
        if (!m_rxWaitSinceMs)
            m_rxWaitSinceMs = nowMs;
        // A missing microphone must not leave an apparently active recorder indefinitely.
        if (nowMs >= m_rxWaitSinceMs && nowMs - m_rxWaitSinceMs >= 2000U)
        {
            if (!m_wavWriter.DataBytesWritten())
                return FailRecording(fnd::StatusCode::DeviceOffline);
            if (StopRecording().is_ok())
                m_recordStatus = fnd::StatusCode::TimedOut;
        }
        return;
    }
    m_rxWaitSinceMs = 0;
    const auto samples = std::span<const std::int16_t>(rxPcm.data(), got.value());
    m_lastRmsLevel = detail::ComputeRms(samples);
    m_audioRxSamples += got.value();
    if (m_wavWriter.DataBytesWritten() > UINT32_MAX - 44U - samples.size_bytes())
        return FailRecording(fnd::StatusCode::NoSpaceLeft);
    if (auto st = m_wavWriter.AppendSamples(samples); !st.is_ok())
        return FailRecording(st);
    if ((nowMs - m_lastRecCheckpointMs) >= 2000ULL)
    {
        m_lastRecCheckpointMs = nowMs;
        if (auto st = m_wavWriter.CheckpointHeader(true); !st.is_ok())
            FailRecording(st);
    }
}

} // namespace gbx::system_image
