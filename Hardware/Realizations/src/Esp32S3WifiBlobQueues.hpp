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

std::size_t QueueItemSize(std::uint32_t handle)
{
    return handle < g_queueItemSizes.size() ? g_queueItemSizes[handle] : 0U;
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
