// Gearbox6 OS - OSI queue callbacks private to Esp32S3WifiBlobOsiV9.cpp.
#pragma once

void* BlobQueueCreate(std::uint32_t len, std::uint32_t itemSize)
{
    if (g_blobOsi == nullptr)
    {
        return nullptr;
    }
    const auto res = g_blobOsi->Base().CreateQueue(itemSize, len);
    if (!res.has_value())
    {
        return nullptr;
    }
    g_queueItemSizes[*res] = itemSize;
    return EncodeHandle(*res);
}

void BlobQueueDelete(void* queue)
{
    if (g_blobOsi && g_blobOsi->PacketQueue().Owns(queue))
    {
        g_blobOsi->PacketQueue().Reset();
        return;
    }
    const std::uint32_t handle = DecodeHandle(queue);
    if (handle < g_queueItemSizes.size())
    {
        g_queueItemSizes[handle] = 0U;
    }
    if (g_blobOsi != nullptr)
    {
        static_cast<void>(g_blobOsi->Base().DestroyQueue(handle));
    }
}

std::int32_t BlobQueueSend(void* queue, void* item, std::uint32_t ticks)
{
    if (g_blobOsi && g_blobOsi->PacketQueue().Owns(queue))
    {
        return g_blobOsi->TransferPacket(item, true, ticks);
    }
    const std::uint32_t handle = DecodeHandle(queue);
    if (g_blobOsi == nullptr || item == nullptr || handle >= g_queueItemSizes.size() ||
        g_queueItemSizes[handle] == 0U)
    {
        return 0;
    }
    const auto span = std::span<const std::uint8_t>{static_cast<const std::uint8_t*>(item),
                                                    g_queueItemSizes[handle]};
    return g_blobOsi->SendQueueWait(handle, span, ticks).is_ok() ? 1 : 0;
}

std::int32_t BlobQueueSendFromIsr(void* queue, void* item, void*)
{
    return BlobQueueSend(queue, item, 0U);
}

std::int32_t BlobQueueRecv(void* queue, void* item, std::uint32_t ticks)
{
    if (g_blobOsi && g_blobOsi->PacketQueue().Owns(queue))
    {
        return g_blobOsi->TransferPacket(item, false, ticks);
    }
    const std::uint32_t handle = DecodeHandle(queue);
    if (g_blobOsi == nullptr || item == nullptr || handle >= g_queueItemSizes.size() ||
        g_queueItemSizes[handle] == 0U)
    {
        return 0;
    }
    const auto span =
        std::span<std::uint8_t>{static_cast<std::uint8_t*>(item), g_queueItemSizes[handle]};
    return g_blobOsi->ReceiveQueueWait(handle, span, ticks).is_ok() ? 1 : 0;
}

std::uint32_t BlobQueueMsgWaiting(void* queue)
{
    if (g_blobOsi && g_blobOsi->PacketQueue().Owns(queue))
    {
        return g_blobOsi->PacketQueue().Depth(g_blobOsi->Base());
    }
    if (g_blobOsi == nullptr)
    {
        return 0U;
    }
    const auto d = g_blobOsi->Base().QueueDepth(DecodeHandle(queue));
    return d.has_value() ? static_cast<std::uint32_t>(*d) : 0U;
}
