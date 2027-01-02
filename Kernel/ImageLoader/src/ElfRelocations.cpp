// Layer 1 — bounded ET_DYN metadata decoding. Only self-contained modules are supported.
#include "ElfRelocations.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Kernel/Architecture/ElfRelocation.hpp"
#include <cstring>

namespace gbx::kernel::loader
{
namespace
{
using foundation::Status;
using foundation::StatusCode;
using Segments = std::span<const ImageSegment>;
using Bytes = std::span<const std::uint8_t>;
constexpr auto kBad = StatusCode::InvalidElfHeader;
struct Metadata
{
    std::uint32_t rela{}, size{}, entry{}, symbols{}, symbolSize{}, plt{}, pltSize{}, pltKind{};
};

const ImageSegment* Find(Segments segments, std::uint32_t address, std::size_t n,
                         bool file = false) noexcept
{
    for (const auto& seg : segments)
    {
        const auto start = seg.info.virtualAddress;
        if (address >= start &&
            foundation::range_within_bounds(address - start, n,
                                            file ? seg.info.fileSize : seg.info.memorySize))
            return &seg;
    }
    return nullptr;
}
Bytes Read(Segments segments, Bytes elf, std::uint32_t address, std::size_t n) noexcept
{
    const auto* seg = Find(segments, address, n, true);
    if (!seg)
        return {};
    return elf.subspan(seg->info.fileOffset + (address - seg->info.virtualAddress), n);
}
Status Decode(Bytes bytes, Metadata& meta) noexcept
{
    if (bytes.empty() || bytes.size() % sizeof(GbxElf32Dynamic))
        return kBad;
    for (std::size_t i = 0; i < bytes.size(); i += sizeof(GbxElf32Dynamic))
    {
        GbxElf32Dynamic d{};
        std::memcpy(&d, bytes.data() + i, sizeof(d));
        switch (d.tag)
        {
        case GBX_ELF_DT_NULL:
            return {};
        case GBX_ELF_DT_RELA:
            meta.rela = d.value;
            break;
        case GBX_ELF_DT_RELASZ:
            meta.size = d.value;
            break;
        case GBX_ELF_DT_RELAENT:
            meta.entry = d.value;
            break;
        case GBX_ELF_DT_SYMTAB:
            meta.symbols = d.value;
            break;
        case GBX_ELF_DT_SYMENT:
            meta.symbolSize = d.value;
            break;
        case GBX_ELF_DT_PLTRELSZ:
            meta.pltSize = d.value;
            break;
        case GBX_ELF_DT_PLTREL:
            meta.pltKind = d.value;
            break;
        case 23:
            meta.plt = d.value;
            break; // DT_JMPREL
        case GBX_ELF_DT_NEEDED:
        case GBX_ELF_DT_REL:
        case GBX_ELF_DT_RELSZ:
        case GBX_ELF_DT_INIT:
        case GBX_ELF_DT_INIT_ARRAY:
            return StatusCode::NotSupported;
        default:
            break;
        }
    }
    return kBad;
}
struct Linker
{
    Segments segments;
    Bytes elf;
    const architecture::IBinaryRelocator& relocator;
    Metadata meta{};
    foundation::Expected<std::uintptr_t> Symbol(std::uint32_t index) const noexcept
    {
        if (!index || !meta.symbols || meta.symbolSize != sizeof(GbxElf32Symbol))
            return Status{StatusCode::SymbolNotFound};
        const auto address =
            meta.symbols + static_cast<std::uint64_t>(index) * sizeof(GbxElf32Symbol);
        if (address > UINT32_MAX)
            return Status{kBad};
        GbxElf32Symbol sym{};
        const auto bytes = Read(segments, elf, static_cast<std::uint32_t>(address), sizeof(sym));
        if (bytes.empty())
            return Status{kBad};
        std::memcpy(&sym, bytes.data(), sizeof(sym));
        if (!sym.shndx)
            return Status{StatusCode::SymbolNotFound};
        const auto* def = Find(segments, sym.value, sym.size ? sym.size : 1U);
        if (!def)
            return Status{StatusCode::OutOfRange};
        return def->address + (sym.value - def->info.virtualAddress);
    }
    Status Apply(const GbxElf32Rela& r) const noexcept
    {
        const auto type = gbx_elf32_reloc_type(r.info);
        const auto operand =
            architecture::ClassifyElfOperand(relocator.supported_elf_machine(), type);
        if (operand == architecture::ElfOperand::Unsupported)
            return StatusCode::UnsupportedRelocation;
        if (operand == architecture::ElfOperand::None)
            return {};
        const auto* seg = Find(segments, r.offset, 4U);
        if (!seg || r.offset % 4U)
            return StatusCode::OutOfRange;
        architecture::RelocationEntry entry{r.offset - seg->info.virtualAddress, type,
                                            gbx_elf32_reloc_symbol(r.info), r.addend};
        std::uintptr_t symbol = 0;
        auto base = seg->address;
        if (operand == architecture::ElfOperand::LinkedPointer)
        {
            // Xtensa ld stores the linked pointer in-place even in .rela.dyn.
            if (entry.symbol_index)
                return kBad;
            const auto stored =
                foundation::read_little_endian_u32(seg->bytes + entry.target_offset);
            const auto linked = r.addend ? static_cast<std::uint32_t>(r.addend) : stored;
            const auto* target = Find(segments, linked, 1U);
            if (!target)
                return StatusCode::OutOfRange;
            base = target->address + (linked - target->info.virtualAddress);
            entry.addend = 0;
        }
        else
        {
            auto resolved = Symbol(entry.symbol_index);
            if (!resolved)
                return resolved.error();
            symbol = *resolved;
        }
        return relocator.apply_relocation(seg->bytes, seg->info.memorySize, base, symbol, entry);
    }
    Status Table(std::uint32_t address, std::uint32_t length) const noexcept
    {
        if (!length)
            return {};
        if (!address || length % sizeof(GbxElf32Rela))
            return kBad;
        const auto data = Read(segments, elf, address, length);
        if (data.empty())
            return kBad;
        for (std::size_t i = 0; i < length; i += sizeof(GbxElf32Rela))
        {
            GbxElf32Rela r{};
            std::memcpy(&r, data.data() + i, sizeof(r));
            if (auto st = Apply(r); !st)
                return st;
        }
        return {};
    }
};
} // namespace
Status RelocateImage(Bytes elf, Segments segments, const architecture::IBinaryRelocator& relocator,
                     std::span<const architecture::RelocationEntry> extra) noexcept
{
    GbxElf32Header header{};
    std::memcpy(&header, elf.data(), sizeof(header));
    Linker link{segments, elf, relocator};
    bool dynamic = false;
    for (std::size_t i = 0; i < header.phnum; ++i)
    {
        GbxElf32ProgramHeader ph{};
        std::memcpy(&ph, elf.data() + header.phoff + i * sizeof(ph), sizeof(ph));
        if (ph.type == GBX_ELF_PT_TLS)
            return StatusCode::NotSupported;
        if (ph.type != GBX_ELF_PT_DYNAMIC)
            continue;
        if (dynamic || ph.filesz > ph.memsz ||
            !foundation::range_within_bounds(ph.offset, ph.filesz, elf.size()))
            return kBad;
        dynamic = true;
        const auto bytes = Read(segments, elf, ph.vaddr, ph.filesz);
        if (bytes.data() != elf.data() + ph.offset)
            return kBad;
        if (auto st = Decode(bytes, link.meta); !st)
            return st;
    }
    const auto& m = link.meta;
    if ((m.size && m.entry != sizeof(GbxElf32Rela)) || (m.pltSize && m.pltKind != GBX_ELF_DT_RELA))
        return kBad;
    if (m.size && m.pltSize && m.rela < static_cast<std::uint64_t>(m.plt) + m.pltSize &&
        m.plt < static_cast<std::uint64_t>(m.rela) + m.size)
        return kBad;
    if (auto st = link.Table(m.rela, m.size); !st)
        return st;
    if (auto st = link.Table(m.plt, m.pltSize); !st)
        return st;
    // Legacy explicit offsets are relative to the first load segment only.
    if (!extra.empty())
    {
        if (dynamic)
            return StatusCode::InvalidArgument;
        const auto& first = segments.front();
        return relocator.apply_relocation_batch(first.bytes, first.info.memorySize, first.address,
                                                extra, {});
    }
    return {};
}
} // namespace gbx::kernel::loader
