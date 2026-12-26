/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   FastbootVars.cpp
 *
 * Fastboot `getvar:` query resolver, `getvar:all` enumerator, partition table
 * lookup helpers, and human-readable signature policy error messages.
 */
#include "gbx/Bootloader/FastbootProtocol.hpp"

#include <cstring>

#include "gbx/Bootloader/LockdownPolicy.hpp"

namespace gbx::bootloader
{

namespace
{

bool LookupStaticVar(const TextBuffer<kFastbootMaxCommandBytes>& key,
                     const IBootSystemActions& actions, usize capacity,
                     TextBuffer<48>& outVal) noexcept
{
    if (key.Equals("version"))
    {
        outVal.Set("0.4");
        return true;
    }
    if (key.Equals("version-bootloader"))
    {
        outVal.Set("gbx-boot-1.0");
        return true;
    }
    if (key.Equals("product"))
    {
        outVal.Set("tdeck-plus");
        return true;
    }
    if (key.Equals("serialno"))
    {
        outVal.Set(actions.DeviceSerial());
        return true;
    }
    if (key.Equals("slot-count"))
    {
        outVal.Set("2");
        return true;
    }
    if (key.Equals("max-download-size"))
    {
        outVal.AppendHex(static_cast<u32>(capacity), false, true, 1);
        return true;
    }
    return false;
}

bool LookupSlotVar(const char* name, const TextBuffer<kFastbootMaxCommandBytes>& key,
                   const BootOtaMetadata& meta, bool metaOk, TextBuffer<48>& outVal) noexcept
{
    if (key.Equals("current-slot"))
    {
        if (!metaOk)
        {
            outVal.Set("unknown");
        }
        else
        {
            outVal.Set(meta.active_slot == BootSlotId::SlotB ? "b" : "a");
        }
        return true;
    }
    if (key.Equals("slot-successful:a") || key.Equals("slot-successful:b"))
    {
        const usize idx = (name[16] == 'b') ? 1 : 0;
        const bool ok =
            metaOk && meta.slots[idx].health_state == BootSlotHealthState::ConfirmedHealthy;
        outVal.Set(ok ? "yes" : "no");
        return true;
    }
    if (key.Equals("slot-unbootable:a") || key.Equals("slot-unbootable:b"))
    {
        const usize idx = (name[16] == 'b') ? 1 : 0;
        const bool unbootable = !metaOk || !meta.slots[idx].is_bootable();
        outVal.Set(unbootable ? "yes" : "no");
        return true;
    }
    return false;
}

} // namespace

void FastbootServer::HandleGetVar(const char* name) noexcept
{
    m_ui.activeOperation = FastbootOperationKind::GetVar;

    if (std::strcmp(name, "all") == 0)
    {
        HandleGetVarAll();
        m_ui.activeOperation = FastbootOperationKind::None;
        return;
    }

    TextBuffer<48> val;
    if (LookupVar(name, val))
    {
        SendOkay(val.CStr());
    }
    else
    {
        SendFail("unknown variable");
    }

    m_ui.activeOperation = FastbootOperationKind::None;
}

void FastbootServer::HandleGetVarAll() noexcept
{
    static constexpr const char* kKeys[] = {
        "version",           "version-bootloader", "product",           "serialno",
        "current-slot",      "slot-count",         "slot-successful:a", "slot-successful:b",
        "slot-unbootable:a", "slot-unbootable:b",  "unlocked",          "secure",
        "max-download-size",
    };

    TextBuffer<48> val;
    for (const char* key : kKeys)
    {
        if (LookupVar(key, val))
        {
            EmitVar(key, val.CStr());
        }
    }

    for (const BootPartitionEntry& part : kDefaultFlashPartitionTable)
    {
        TextBuffer<40> sizeKey("partition-size:");
        sizeKey.Append(part.label);

        val.Clear();
        val.AppendHex(part.size_bytes, false, true, 1);
        EmitVar(sizeKey.CStr(), val.CStr());

        TextBuffer<40> typeKey("partition-type:");
        typeKey.Append(part.label);
        EmitVar(typeKey.CStr(), PartitionTypeName(part.id));
    }

    SendOkay();
}

bool FastbootServer::LookupVar(const char* name, TextBuffer<48>& outVal) noexcept
{
    outVal.Clear();
    if (!name)
    {
        return false;
    }

    TextBuffer<kFastbootMaxCommandBytes> key(name);
    if (LookupStaticVar(key, m_actions, m_capacity, outVal))
    {
        return true;
    }

    BootControlBlock bcb{};
    if (!m_store.LoadControlBlock(bcb))
    {
        bcb = BootMetadataStore::DefaultControlBlock();
    }

    // Derive lock/secure flags from both BCB policy and hardware fuses so status cannot spoof.
    const LockdownEvaluation eval = LockdownGuard::Evaluate(m_security.ReadSnapshot(), bcb);
    if (key.Equals("unlocked"))
    {
        outVal.Set(eval.effective_locked_status ? "no" : "yes");
        return true;
    }
    if (key.Equals("secure"))
    {
        outVal.Set(eval.effective_locked_status ? "yes" : "no");
        return true;
    }

    BootOtaMetadata meta{};
    const bool metaOk = m_store.LoadOta(meta);
    if (LookupSlotVar(name, key, meta, metaOk, outVal))
    {
        return true;
    }

    if (key.StartsWith("partition-size:"))
    {
        const BootPartitionEntry* part = FindPartitionByName(name + 15);
        if (!part)
        {
            return false;
        }
        outVal.AppendHex(part->size_bytes, false, true, 1);
        return true;
    }
    if (key.StartsWith("partition-type:"))
    {
        const BootPartitionEntry* part = FindPartitionByName(name + 15);
        if (!part)
        {
            return false;
        }
        outVal.Set(PartitionTypeName(part->id));
        return true;
    }

    return false;
}

const BootPartitionEntry* FastbootServer::FindPartitionByName(const char* name) noexcept
{
    if (!name)
    {
        return nullptr;
    }

    for (const BootPartitionEntry& part : kDefaultFlashPartitionTable)
    {
        if (std::strcmp(part.label, name) == 0)
        {
            return &part;
        }
    }

    return nullptr;
}

const char* FastbootServer::PartitionTypeName(BootPartitionId id) noexcept
{
    if (id == BootPartitionId::LittleFsConfig)
    {
        return "littlefs";
    }

    return "raw";
}

const char* FastbootServer::SignatureErrorMessage(SignatureCheckResult res) noexcept
{
    switch (res)
    {
    case SignatureCheckResult::Verified:
        return "ok";
    case SignatureCheckResult::EnvelopeMissing:
        return "missing signature envelope";
    case SignatureCheckResult::EnvelopeCorrupt:
        return "corrupt signature envelope";
    case SignatureCheckResult::DigestMismatch:
        return "payload sha256 mismatch";
    case SignatureCheckResult::OwnerKeyMissing:
        return "owner key missing";
    case SignatureCheckResult::VerifierUnavailable:
        return "ed25519 verifier unavailable";
    case SignatureCheckResult::SignatureInvalid:
        return "invalid ed25519 signature";
    }

    return "signature check failed";
}

} // namespace gbx::bootloader
