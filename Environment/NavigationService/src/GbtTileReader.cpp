/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   GbtTileReader.cpp
 *
 * OSM `.gbt` offline SD tile reader and LRU pixel cache backed by caller memory
 * implementing `MapOverlayData::readTileRow` with CRC32 integrity verification.
 */

#include "gbx/Environment/NavigationService/GbtTileReader.hpp"

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::environment::navigation_service
{

foundation::Status GbtTileReader::Initialize(std::span<std::uint8_t> cacheArena,
                                             std::span<std::uint8_t> payloadScratch,
                                             std::uint16_t tileSizePx, std::size_t slotCount,
                                             GbtTileFileLoader loader) noexcept
{
    if (tileSizePx == 0U || tileSizePx > 256U || slotCount == 0U || slotCount > kMaxCacheSlots ||
        payloadScratch.size() < api::navigation::kGbtHeaderBytes || loader.loadTileFile == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t pixelsPerTile =
        static_cast<std::size_t>(tileSizePx) * static_cast<std::size_t>(tileSizePx);
    const std::size_t bytesPerTile = pixelsPerTile * sizeof(std::uint16_t);
    const auto aligned = (reinterpret_cast<std::uintptr_t>(cacheArena.data()) + 1U) &
                         ~static_cast<std::uintptr_t>(1U);
    const auto skip =
        static_cast<std::size_t>(aligned - reinterpret_cast<std::uintptr_t>(cacheArena.data()));
    if (skip >= cacheArena.size() || (cacheArena.size() - skip) < (bytesPerTile * slotCount))
    {
        return foundation::StatusCode::BufferTooSmall;
    }

    m_tileSizePx = tileSizePx;
    m_slotCount = slotCount;
    m_payloadScratch = payloadScratch;
    m_loader = loader;
    m_tickCounter = 0ULL;
    m_stats = api::navigation::GbtTileCacheStats{};
    m_stats.slotCapacity = static_cast<std::uint32_t>(slotCount);

    std::uint8_t* cursor = cacheArena.data() + skip;
    for (std::size_t i = 0U; i < kMaxCacheSlots; ++i)
    {
        m_slots[i] = CacheSlot{};
        if (i < slotCount)
        {
            m_slots[i].pixels = reinterpret_cast<std::uint16_t*>(cursor);
            cursor += bytesPerTile;
        }
    }
    return foundation::Status::ok();
}

void GbtTileReader::EncodeHeader(
    const api::navigation::GbtTileHeader& header,
    std::span<std::uint8_t, api::navigation::kGbtHeaderBytes> out) noexcept
{
    out[0] = api::navigation::kGbtMagic[0];
    out[1] = api::navigation::kGbtMagic[1];
    out[2] = api::navigation::kGbtMagic[2];
    out[3] = api::navigation::kGbtMagic[3];
    out[4] = header.version;
    out[5] = static_cast<std::uint8_t>(header.encoding);
    out[6] = header.zoom;
    out[7] = header.paletteCountMinusOne;
    foundation::write_little_endian_u16(out.data() + 8U, header.widthPx);
    foundation::write_little_endian_u16(out.data() + 10U, header.heightPx);
    foundation::write_little_endian_u32(out.data() + 12U, header.tileX);
    foundation::write_little_endian_u32(out.data() + 16U, header.tileY);
    foundation::write_little_endian_u32(out.data() + 20U, header.payloadBytes);
}

foundation::Expected<api::navigation::GbtTileHeader>
GbtTileReader::ParseHeader(std::span<const std::uint8_t> bytes) noexcept
{
    if (bytes.size() < api::navigation::kGbtHeaderBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (bytes[0] != api::navigation::kGbtMagic[0] || bytes[1] != api::navigation::kGbtMagic[1] ||
        bytes[2] != api::navigation::kGbtMagic[2] || bytes[3] != api::navigation::kGbtMagic[3] ||
        bytes[4] != api::navigation::kGbtFormatVersion)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    api::navigation::GbtTileHeader hdr{};
    hdr.version = bytes[4];
    hdr.encoding = static_cast<api::navigation::GbtTileEncoding>(bytes[5]);
    hdr.zoom = bytes[6];
    hdr.paletteCountMinusOne = bytes[7];
    hdr.widthPx = foundation::read_little_endian_u16(bytes.data() + 8U);
    hdr.heightPx = foundation::read_little_endian_u16(bytes.data() + 10U);
    hdr.tileX = foundation::read_little_endian_u32(bytes.data() + 12U);
    hdr.tileY = foundation::read_little_endian_u32(bytes.data() + 16U);
    hdr.payloadBytes = foundation::read_little_endian_u32(bytes.data() + 20U);
    return hdr;
}

bool GbtTileReader::DecodePayload(const api::navigation::GbtTileHeader& hdr,
                                  std::span<const std::uint8_t> payload,
                                  std::uint16_t* outPixels) const noexcept
{
    const std::size_t totalPixels =
        static_cast<std::size_t>(hdr.widthPx) * static_cast<std::size_t>(hdr.heightPx);
    if (hdr.encoding == api::navigation::GbtTileEncoding::RawRgb565)
    {
        if (payload.size() != totalPixels * 2U)
        {
            return false;
        }
        for (std::size_t i = 0U; i < totalPixels; ++i)
        {
            outPixels[i] = foundation::read_little_endian_u16(payload.data() + (i * 2U));
        }
        return true;
    }
    if (hdr.encoding == api::navigation::GbtTileEncoding::Indexed8Raw)
    {
        const std::size_t palCount = static_cast<std::size_t>(hdr.paletteCountMinusOne) + 1U;
        const std::size_t palBytes = palCount * 2U;
        if (payload.size() != palBytes + totalPixels)
        {
            return false;
        }
        std::array<std::uint16_t, 256U> palette{};
        for (std::size_t c = 0U; c < palCount; ++c)
        {
            palette[c] = foundation::read_little_endian_u16(payload.data() + (c * 2U));
        }
        const std::uint8_t* idx = payload.data() + palBytes;
        for (std::size_t p = 0U; p < totalPixels; ++p)
        {
            if (idx[p] >= palCount)
            {
                return false;
            }
            outPixels[p] = palette[idx[p]];
        }
        return true;
    }
    if (hdr.encoding == api::navigation::GbtTileEncoding::Rgb565RunLength)
    {
        std::size_t inPos = 0U;
        std::size_t outPos = 0U;
        while (inPos < payload.size() && outPos < totalPixels)
        {
            const std::uint8_t ctrl = payload[inPos++];
            if (ctrl < 128U)
            {
                const std::size_t run = static_cast<std::size_t>(ctrl) + 1U;
                if (inPos + 2U > payload.size() || outPos + run > totalPixels)
                {
                    return false;
                }
                const std::uint16_t color =
                    foundation::read_little_endian_u16(payload.data() + inPos);
                inPos += 2U;
                for (std::size_t k = 0U; k < run; ++k)
                {
                    outPixels[outPos++] = color;
                }
            }
            else
            {
                const std::size_t lit = static_cast<std::size_t>(ctrl - 128U) + 1U;
                if (inPos + (lit * 2U) > payload.size() || outPos + lit > totalPixels)
                {
                    return false;
                }
                for (std::size_t k = 0U; k < lit; ++k)
                {
                    outPixels[outPos++] =
                        foundation::read_little_endian_u16(payload.data() + inPos);
                    inPos += 2U;
                }
            }
        }
        return outPos == totalPixels && inPos == payload.size();
    }
    return false;
}

std::size_t GbtTileReader::SelectVictimSlot(bool& foundEmpty) const noexcept
{
    std::size_t victim = 0U;
    foundEmpty = false;
    for (std::size_t i = 0U; i < m_slotCount; ++i)
    {
        if (!m_slots[i].valid)
        {
            foundEmpty = true;
            return i;
        }
        if (m_slots[i].lastUsedTick < m_slots[victim].lastUsedTick)
        {
            victim = i;
        }
    }
    return victim;
}

const GbtTileReader::CacheSlot* GbtTileReader::FindOrLoadTile(std::uint8_t zoom,
                                                              std::uint32_t tileX,
                                                              std::uint32_t tileY) const noexcept
{
    if (m_slotCount == 0U || m_loader.loadTileFile == nullptr)
    {
        return nullptr;
    }
    for (std::size_t i = 0U; i < m_slotCount; ++i)
    {
        if (m_slots[i].valid && m_slots[i].zoom == zoom && m_slots[i].tileX == tileX &&
            m_slots[i].tileY == tileY)
        {
            m_slots[i].lastUsedTick = ++m_tickCounter;
            m_stats.cacheHits += 1U;
            return &m_slots[i];
        }
    }

    m_stats.cacheMisses += 1U;
    const auto readRes =
        m_loader.loadTileFile(m_loader.context, zoom, tileX, tileY, m_payloadScratch);
    if (!readRes.has_value() || readRes.value() < api::navigation::kGbtHeaderBytes + 4U)
    {
        m_stats.decodeErrors += 1U;
        return nullptr;
    }
    const auto raw = m_payloadScratch.first(readRes.value());
    const auto hdrRes = ParseHeader(raw);
    if (!hdrRes.has_value())
    {
        m_stats.decodeErrors += 1U;
        return nullptr;
    }
    const auto& hdr = hdrRes.value();
    const std::size_t expectedTotal = api::navigation::kGbtHeaderBytes + hdr.payloadBytes + 4U;
    if (hdr.widthPx != m_tileSizePx || hdr.heightPx != m_tileSizePx || raw.size() < expectedTotal)
    {
        m_stats.decodeErrors += 1U;
        return nullptr;
    }
    const auto payload = raw.subspan(api::navigation::kGbtHeaderBytes, hdr.payloadBytes);
    const std::uint32_t expectedCrc = foundation::read_little_endian_u32(
        raw.data() + api::navigation::kGbtHeaderBytes + hdr.payloadBytes);
    if (foundation::Crc32::Compute(payload) != expectedCrc)
    {
        m_stats.decodeErrors += 1U;
        return nullptr;
    }

    bool foundEmpty = false;
    const std::size_t victim = SelectVictimSlot(foundEmpty);
    if (!DecodePayload(hdr, payload, m_slots[victim].pixels))
    {
        m_stats.decodeErrors += 1U;
        return nullptr;
    }
    if (!foundEmpty)
    {
        m_stats.evictions += 1U;
    }
    else
    {
        m_stats.activeSlots += 1U;
    }
    m_slots[victim].zoom = zoom;
    m_slots[victim].tileX = tileX;
    m_slots[victim].tileY = tileY;
    m_slots[victim].lastUsedTick = ++m_tickCounter;
    m_slots[victim].valid = true;
    return &m_slots[victim];
}

bool GbtTileReader::ReadTileRowCallback(const void* ctx, std::uint8_t zoom, std::int32_t worldX,
                                        std::int32_t worldY, std::uint16_t* dst,
                                        std::int32_t w) noexcept
{
    if (ctx == nullptr)
    {
        return false;
    }
    return static_cast<const GbtTileReader*>(ctx)->ReadTileRow(zoom, worldX, worldY, dst, w);
}

bool GbtTileReader::ReadTileRow(std::uint8_t zoom, std::int32_t worldX, std::int32_t worldY,
                                std::uint16_t* dst, std::int32_t w) const noexcept
{
    if (dst == nullptr || w <= 0 || m_tileSizePx == 0U || worldX < 0 || worldY < 0)
    {
        return false;
    }
    const auto ts = static_cast<std::int32_t>(m_tileSizePx);
    const std::uint32_t tileY = static_cast<std::uint32_t>(worldY / ts);
    const std::int32_t rowInTile = worldY % ts;
    std::int32_t done = 0;
    while (done < w)
    {
        const std::int32_t curX = worldX + done;
        const std::uint32_t tileX = static_cast<std::uint32_t>(curX / ts);
        const std::int32_t colInTile = curX % ts;
        const CacheSlot* slot = FindOrLoadTile(zoom, tileX, tileY);
        if (slot == nullptr)
        {
            return false;
        }
        const std::int32_t copyCols = (ts - colInTile) < (w - done) ? (ts - colInTile) : (w - done);
        const std::uint16_t* srcRow =
            slot->pixels + (static_cast<std::size_t>(rowInTile) * m_tileSizePx) + colInTile;
        for (std::int32_t c = 0; c < copyCols; ++c)
        {
            dst[done + c] = srcRow[c];
        }
        done += copyCols;
    }
    return true;
}

void GbtTileReader::InvalidateCache() noexcept
{
    for (CacheSlot& slot : m_slots)
    {
        slot.valid = false;
        slot.lastUsedTick = 0ULL;
    }
    m_stats.activeSlots = 0U;
}

} // namespace gbx::environment::navigation_service
