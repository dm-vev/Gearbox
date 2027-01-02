// Verification — use the actual table installed by TDeckRuntimeAssembly.
#pragma once

struct DispatchIo
{
    GbxSystemCallFrame frame{};
    std::uintptr_t lo{}, hi{};
    gbx::api::ipc::MessageHeader header{};
    gbx::api::ipc::ReceivedChannelPacket packet{};
    std::array<std::uint8_t, 3> payload{1, 2, 3}, result{};
    decltype(gbx::api::storage::Path::parse_normalized("/")) path =
        gbx::api::storage::Path::parse_normalized("/sd/apps/notes/manifest.json");
    gbx::api::storage::OpenOptions opts = gbx::api::storage::OpenOptions::read_only();
};
static_assert(sizeof(DispatchIo) <= 8192);
void CheckWorld1(const GbxSystemCallTableV1& table, sys::TDeckStorageClock& clock,
                 DispatchIo& io) noexcept
{
    auto& [frame, lo, hi, header, packet, payload, result, path, opts] = io;
    auto call = [&](std::uint32_t op)
    {
        frame.syscall_number = op;
        return fnd::Status{table.invoke(table.gate_context, &frame, &lo, &hi)};
    };
    const auto us = clock.RtcAdapter().ReadMonotonicRtcUs();
    Check(call(GBX_SYSCALL_CLOCK_READ).is_ok() && ((std::uint64_t{hi} << 32U) | lo) == us * 1000ULL,
          "Clock uses nanoseconds");
    frame.arg0 = 2U;
    Check(call(GBX_SYSCALL_CLOCK_READ).is_ok() &&
              ((std::uint64_t{hi} << 32U) | lo) ==
                  static_cast<std::uint64_t>(clock.NowUtc().unix_seconds),
          "UTC uses clock 2");
    frame = {};
    Check(call(GBX_SYSCALL_SYSTEM_INFO).is_ok() && lo == GBX_ABI_VERSION_MAJOR,
          "Production system info");
    Check(call(GBX_SYSCALL_CHANNEL_CREATE_PAIR).is_ok() && lo && hi, "Channel creation");
    const auto a = lo, b = hi;
    namespace ipc = gbx::api::ipc;
    header = ipc::MessageHeader::make_one_way(ipc::ProtocolId{1U}, 1U);
    header.payload_bytes = 3;
    auto ptr = [](auto* value) { return reinterpret_cast<std::uintptr_t>(value); };
    frame = {0, 0, a, ptr(&header), ptr(payload.data()), payload.size(), 0, 0};
    Check(call(GBX_SYSCALL_CHANNEL_SEND_ASYNC).is_ok(), "Channel send");
    frame = {0, 0, b, ptr(&packet), ptr(result.data()), result.size(), 0, 0};
    Check(call(GBX_SYSCALL_CHANNEL_RECEIVE).is_ok() && result == payload, "Channel receive");
    frame = {};
    frame.arg0 = a;
    frame.arg1 = GBX_RIGHT_READ;
    Check(call(GBX_SYSCALL_HANDLE_DUPLICATE).is_ok(), "Handle duplicate");
    frame.arg0 = lo;
    Check(call(GBX_SYSCALL_CHANNEL_SEND_ASYNC).code() == fnd::StatusCode::InsufficientRights,
          "Attenuated rights");
    Check(call(GBX_SYSCALL_HANDLE_CLOSE).is_ok() &&
              call(GBX_SYSCALL_HANDLE_CLOSE).code() == fnd::StatusCode::StaleHandle,
          "Stale handle");
    frame = {};
    frame.arg0 = 1;
    frame.arg1 = 2;
    Check(call(GBX_SYSCALL_SEMAPHORE_CREATE).is_ok(), "Semaphore create");
    frame.arg0 = lo;
    Check(call(GBX_SYSCALL_SEMAPHORE_WAIT).is_ok() &&
              call(GBX_SYSCALL_SEMAPHORE_WAIT).code() == fnd::StatusCode::WouldBlock,
          "Semaphore consume");
    Check(call(GBX_SYSCALL_VFS_WRITEV).code() == fnd::StatusCode::CapabilityMissing,
          "Write policy");
    Check(call(GBX_SYSCALL_ENDPOINT_CONNECT).code() == fnd::StatusCode::CapabilityMissing,
          "IPC policy");
    frame = {0, 0, ptr(&*path), ptr(&opts), 0, 0, 0, 0};
    Check(call(GBX_SYSCALL_VFS_OPEN).is_ok(), "Open with package scope");
    frame = {0, 0, lo, ptr(result.data()), 3, 0, 0, 0};
    Check(call(GBX_SYSCALL_VFS_READV).is_ok() && lo == 3 && result[0] == '{',
          "Read via VFS handle");
    Check(call(GBX_SYSCALL_HANDLE_CLOSE).is_ok(), "VFS handle close");
}
