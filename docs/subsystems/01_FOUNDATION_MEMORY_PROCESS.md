# Фаза 1: Разделение Hardware-Independent / Hardware-Dependent, `Foundation`, `MemoryManagement`, `ProcessManagement` и `ImageLoader`

> Архитектурный инвариант Фазы 1: **переносимое ядро не содержит ни одной строки, зависящей от Xtensa, ESP32-S3, PMS, 64 KB страниц или ELF-форматов.** Инвариант проверяется механически на каждом запуске `scripts/check_invariants.py --strict`.

---

## 1. Граница Hardware-Independent vs Hardware-Dependent

```text
  [Kernel/ImageLoader]  (форматы .gbx/.gbdl/ELF32 — сверху!)
       │         │                         │
       ▼         ▼                         ▼
[Kernel/ProcessManagement] ──► [Kernel/MemoryManagement]
       │                                   │
       └──────────────┬────────────────────┘
                      ▼
       [Kernel/Architecture/Interfaces]  (чистые переносимые интерфейсы)
       • IThreadContextBackend (opaque ThreadContextHandle)
       • IAddressSpaceHardware (runtime GbxMemoryGeometry)
       • IInterruptController  (IRQ mask, core_id, IPI, sleep)
       • IBinaryRelocator      (CPU relocation math)
                      ▲
          ┌───────────┴────────────┐
          │                        │
[Kernel/Architecture/Esp32S3]  [Kernel/Architecture/HostSimulator]
• XtensaHardwareContext        • HostThreadContextBackend
• Esp32S3AddressSpaceHardware  • HostAddressSpaceHardware
  (64 KB MMU + World0/1 PMS)   • HostInterruptController
• Esp32S3InterruptController   • HostBinaryRelocator
• XtensaBinaryRelocator
```

1. **Переносимый `Process`** (`Kernel/ProcessManagement/Process.hpp`) — чистый контейнер исполнения: `ProcessId`, `Job*`, `AddressSpace`, `TlsfAllocator`, `HandleTable`, `CapabilityEnforcer`, `ExceptionChannel`, `ProcessState`, список `Thread`. **Ничего не знает про ELF, `.gbx`, `.gbdl` и CPU.**
2. **Переносимый `Thread`** (`Kernel/ProcessManagement/Thread.hpp`) — хранит только непрозрачный `architecture::ThreadContextHandle`, приоритеты (`base_priority` / `effective_priority`), цепочку Priority Inheritance и дедлайны. **Ничего не знает про регистры Xtensa.**
3. **Переносимый `AddressSpace`** (`Kernel/MemoryManagement/AddressSpace.hpp`) — дерево `VirtualMemoryRegion` и `VirtualMemoryObject`, запрашивает геометрию страниц (`page_size_bytes`) у `architecture::IAddressSpaceHardware` в рантайме (64 KB на ESP32-S3, 4 KB на Host).
4. **Переносимый `GbxCrashMinidump`** (`Contracts/Core/CrashReport.h`) — содержит нормализованные поля (`instruction_pointer`, `stack_pointer`, `fault_address`, `backtrace_addresses[]`) + непрозрачный блок `arch_register_bytes[128]`, который декодируется только в `Contracts/Architecture/Esp32S3/XtensaArchitecture.h`.
5. **Отдельный `Kernel/ImageLoader`** + **`Contracts/BinaryFormat`** — парсит `.gbx`, `.gbdl`, `.gbsl` и ELF32, дедуплицирует разделяемые RX-страницы `.gbdl` в `DynamicLibraryRegistry` (снаружи от `Process`!), а CPU-релокации отдаёт в `architecture::IBinaryRelocator`.
