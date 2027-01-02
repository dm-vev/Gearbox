cmake_minimum_required(VERSION 3.22)

project(Gearbox6
  VERSION 0.1.0
  DESCRIPTION "Gearbox6 OS — Bare-Metal C++20 Hybrid Microkernel for LilyGO T-Deck Plus (ESP32-S3)"
  LANGUAGES C CXX
)

# ---------------------------------------------------------------------------
# Build Options
# ---------------------------------------------------------------------------
set(GEARBOX_TARGET "host" CACHE STRING "Target architecture: host or esp32s3")
set_property(CACHE GEARBOX_TARGET PROPERTY STRINGS "host" "esp32s3")

if(NOT GEARBOX_TARGET STREQUAL "host" AND NOT GEARBOX_TARGET STREQUAL "esp32s3")
  message(FATAL_ERROR "Invalid GEARBOX_TARGET='${GEARBOX_TARGET}'. Must be 'host' or 'esp32s3'.")
endif()

if(GEARBOX_TARGET STREQUAL "host")
  option(GEARBOX_ENABLE_SANITIZERS "Enable ASan + UBSan on host target" ON)
  option(GEARBOX_ENABLE_SDL2 "Enable optional SDL2 320x240 display window on host" ON)
else()
  option(GEARBOX_ENABLE_SANITIZERS "Enable ASan + UBSan on host target" OFF)
  option(GEARBOX_ENABLE_SDL2 "Enable optional SDL2 320x240 display window on host" OFF)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Global Embedded C++20 / C2x Compiler Flags
# ---------------------------------------------------------------------------
add_library(gearbox_compile_options INTERFACE)
target_compile_options(gearbox_compile_options INTERFACE
  $<$<COMPILE_LANGUAGE:CXX>:
    -std=c++20
    -fno-exceptions
    -fno-rtti
    -ffunction-sections
    -fdata-sections
    -Wall
    -Wextra
    -Werror
    -Wpedantic
    -Wshadow
  >
  $<$<COMPILE_LANGUAGE:C>:
    -std=c2x
    -ffunction-sections
    -fdata-sections
    -Wall
    -Wextra
    -Werror
    -Wpedantic
  >
)
target_link_options(gearbox_compile_options INTERFACE
  -Wl,--gc-sections
)

if(GEARBOX_TARGET STREQUAL "host")
  target_compile_definitions(gearbox_compile_options INTERFACE GEARBOX_TARGET_HOST=1)
  if(GEARBOX_ENABLE_SANITIZERS)
    target_compile_options(gearbox_compile_options INTERFACE
      -fsanitize=address,undefined
      -fno-omit-frame-pointer
    )
    target_link_options(gearbox_compile_options INTERFACE
      -fsanitize=address,undefined
      -fno-omit-frame-pointer
    )
  endif()
elseif(GEARBOX_TARGET STREQUAL "esp32s3")
  target_compile_definitions(gearbox_compile_options INTERFACE GEARBOX_TARGET_ESP32S3=1)
endif()

# ---------------------------------------------------------------------------
# Layer 1 — Freestanding Libraries, Bootloader, Hardware, Devices, Kernel
# ---------------------------------------------------------------------------
add_library(GbxFoundation STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/PlatformFoundationRuntime.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/Crc32.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/BinaryWriter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/BinaryReader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/AsciiText.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/CheckpointEnvelope.cpp"
)
target_include_directories(GbxFoundation PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/include"
)
target_link_libraries(GbxFoundation PUBLIC gearbox_compile_options)

add_library(GbxCoroutines INTERFACE)
target_include_directories(GbxCoroutines INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Coroutines/include"
)
target_link_libraries(GbxCoroutines INTERFACE GbxFoundation)

add_library(GbxKernelAbi INTERFACE)
target_include_directories(GbxKernelAbi INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Abi/Core/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Abi/BinaryFormat/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Abi/MemoryManagement/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Abi/Messaging/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Abi/ProcessManagement/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Abi/VirtualFileSystem/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Abi/Architecture/Xtensa/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Abi/Architecture/EspressifEsp32S3/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Abi/Architecture/HostCpu/include"
)
target_link_libraries(GbxKernelAbi INTERFACE gearbox_compile_options)

add_library(GbxMemoryManagement STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/MemoryManagement/src/TlsfAllocator.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/MemoryManagement/src/TlsfRestore.cpp"
)
target_include_directories(GbxMemoryManagement PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/MemoryManagement/include"
)
target_link_libraries(GbxMemoryManagement PUBLIC
  GbxFoundation
  GbxKernelAbi
)

add_library(GbxBootloader STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/BootControlBlock.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/BootMetadataStore.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/BootCrypto.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/BootEd25519.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/BootSha256.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/BootSha512.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/BootImage.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/BootDecisionEngine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/OtaUpdateManager.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/OtaTrailer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/UsbMscBotProtocol.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/RecoverySdFatReader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/RecoverySdDirectory.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/FastbootProtocol.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/FastbootVars.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/FastbootCommands.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/FastbootFlashOps.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/LockdownPolicy.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/RecoveryMenuModel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/RecoveryMenuActions.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/RecoveryRenderer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/RecoveryRendererFont.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/src/RecoveryRendererScreens.cpp"
)
target_include_directories(GbxBootloader PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/include"
)
target_link_libraries(GbxBootloader PUBLIC GbxFoundation)

add_library(GbxHardwareAbstract INTERFACE)
target_include_directories(GbxHardwareAbstract INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Abstract/include"
)
target_link_libraries(GbxHardwareAbstract INTERFACE GbxFoundation)

add_library(GbxHardwareControllers STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Controllers/src/SpiArbiterQueue.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Controllers/src/QwertyLayoutMapper.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Controllers/src/HallTrackballDecoder.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Controllers/src/TouchPointNormalizer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Controllers/src/WakeSourceCoordinator.cpp"
)
target_include_directories(GbxHardwareControllers PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Controllers/include"
)
target_link_libraries(GbxHardwareControllers PUBLIC GbxHardwareAbstract)

add_library(GbxHardwareRealizations STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3CryptoAccel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3CryptoAead.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3CryptoHmac.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Curve25519.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Ed25519.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Sha512.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3HmacEfuse.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Sx1262Driver.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Sx1262Power.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Sx1262ArbitratedBus.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Sx1262Calibration.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Sx1262Transceiver.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiOsiAdapter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiOsiQueue.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiOsiExtended.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiOsiEvents.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiOsiExtendedTable.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiOsiPool.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiOsiTable.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiBlobOsiV9.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiBlobWait.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiBlobOsiV9Mem.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiBlobOsiV9Stubs.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiBlobOsiV9Log.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiBlobOsiV9Table.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiBlobGlue.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3WifiPhyInit.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Wpa2AesUnwrap.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Wpa2Crypto.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Wpa2PskSupplicant.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Spi2MmioPort.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3Spi2BusArbiter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3SdSpiDevice.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3SdSpiProtocol.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3FlashMemoryPort.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3FlashBlockDevice.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3RtcClock.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3I2sAudioDriver.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3I2sAudioRx.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3I2sRegs.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3GnssProtocol.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3GnssSentences.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3GnssUartDriver.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/UsbMassStorageBot.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/UsbMassStorageIo.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/UsbCdcSerial.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3UsbModeController.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/src/Esp32S3UsbPhy.cpp"
)
target_include_directories(GbxHardwareRealizations PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Hardware/Realizations/include"
)
target_link_libraries(GbxHardwareRealizations PUBLIC GbxHardwareControllers)

if(GEARBOX_TARGET STREQUAL "esp32s3")
  set(GBX_ESP32S3_RADIO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/EspressifEsp32S3Radio")
  target_link_libraries(GbxHardwareRealizations PRIVATE
    "-Wl,--start-group"
    "${GBX_ESP32S3_RADIO_DIR}/libnet80211.a"
    "${GBX_ESP32S3_RADIO_DIR}/libpp.a"
    "${GBX_ESP32S3_RADIO_DIR}/libcore.a"
    "${GBX_ESP32S3_RADIO_DIR}/libphy.a"
    "${GBX_ESP32S3_RADIO_DIR}/libcoexist.a"
    "-Wl,--end-group"
  )
endif()

add_library(GbxKernelArchitecture STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Isa/HostCpu/src/HostRelocator.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Isa/Xtensa/src/XtensaRelocator.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Isa/Xtensa/src/XtensaIsaBackend.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Isa/Xtensa/src/XtensaExceptionHandler.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Isa/Xtensa/src/XtensaInterruptRouter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Realizations/EspressifEsp32S3/src/Esp32S3MmuPmsRegs.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Realizations/EspressifEsp32S3/src/HybridXipMmu.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Realizations/EspressifEsp32S3/src/Esp32S3InterruptTimerRuntime.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Realizations/EspressifEsp32S3/src/EspressifEsp32S3Realization.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Realizations/EspressifEsp32S3/src/EspressifEsp32S3Controllers.cpp"
)
target_include_directories(GbxKernelArchitecture PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Interfaces/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Isa/Xtensa/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Isa/HostCpu/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Realizations/EspressifEsp32S3/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Realizations/HostPosixSoC/include"
)
target_link_libraries(GbxKernelArchitecture PUBLIC
  GbxFoundation
  GbxKernelAbi
)

add_library(GbxDevicesInterfaces INTERFACE)
target_include_directories(GbxDevicesInterfaces INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/Interfaces/include"
)
target_link_libraries(GbxDevicesInterfaces INTERFACE
  GbxHardwareAbstract
  GbxKernelArchitecture
)

add_library(GbxDeviceHostSimulator STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/HostSimulatorDevice/src/VirtualDisplayDevice.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/HostSimulatorDevice/src/VirtualKeyboardDevice.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/HostSimulatorDevice/src/VirtualTrackballDevice.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/HostSimulatorDevice/src/VirtualTouchDevice.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/HostSimulatorDevice/src/VirtualSdStorageDevice.cpp"
)
target_include_directories(GbxDeviceHostSimulator PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/HostSimulatorDevice/include"
)
target_link_libraries(GbxDeviceHostSimulator PUBLIC
  GbxDevicesInterfaces
  GbxHardwareRealizations
)

add_library(GbxDeviceLilygoTDeckPlus STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/LilygoTDeckPlus/src/LilygoTDeckPlusDevice.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/LilygoTDeckPlus/src/TDeckPlusBoardProfile.cpp"
)
target_include_directories(GbxDeviceLilygoTDeckPlus PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/LilygoTDeckPlus/include"
)
target_link_libraries(GbxDeviceLilygoTDeckPlus PUBLIC
  GbxDevicesInterfaces
  GbxHardwareRealizations
)

add_library(GbxDeviceLilygoTDeckStandard STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/LilygoTDeckStandard/src/TDeckStandardBoardProfile.cpp"
)
target_include_directories(GbxDeviceLilygoTDeckStandard PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Devices/LilygoTDeckStandard/include"
)
target_link_libraries(GbxDeviceLilygoTDeckStandard PUBLIC
  GbxDevicesInterfaces
  GbxHardwareRealizations
)

add_library(GbxKernelMemory STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/MemoryManagement/src/MemoryQuotaTracker.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/MemoryManagement/src/AppPsramArena.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/MemoryManagement/src/ArenaManager.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/MemoryManagement/src/PsramPoolManager.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/MemoryManagement/src/PsramSnapshotStore.cpp"
)
target_include_directories(GbxKernelMemory PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/MemoryManagement/include"
)
target_link_libraries(GbxKernelMemory PUBLIC
  GbxFoundation
  GbxMemoryManagement
  GbxKernelAbi
  GbxKernelArchitecture
)

add_library(GbxKernelProcess STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ProcessManagement/src/HandleTable.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ProcessManagement/src/RunQueue.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ProcessManagement/src/TicklessTimerQueue.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ProcessManagement/src/PriorityInheritanceLock.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ProcessManagement/src/DualCoreScheduler.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ProcessManagement/src/SchedulerWait.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ProcessManagement/src/DualCoreRuntime.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ProcessManagement/src/TaskRuntime.cpp"
)
target_include_directories(GbxKernelProcess PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ProcessManagement/include"
)
target_link_libraries(GbxKernelProcess PUBLIC
  GbxFoundation
  GbxMemoryManagement
  GbxKernelAbi
  GbxKernelArchitecture
  GbxKernelMemory
)

add_library(GbxKernelImageLoader STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ImageLoader/src/ElfRelocations.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ImageLoader/src/ElfSegmentValidator.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ImageLoader/src/PackageVerifier.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ImageLoader/src/GbxImageLoader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ImageLoader/src/GbxImageLayout.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ImageLoader/src/GbxManifestParser.cpp"
)
target_include_directories(GbxKernelImageLoader PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ImageLoader/include"
)
target_link_libraries(GbxKernelImageLoader PUBLIC
  GbxFoundation
  GbxKernelAbi
  GbxKernelArchitecture
  GbxKernelMemory
  GbxKernelProcess
  GbxKernelMessaging
)

add_library(GbxKernelMessaging STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Messaging/src/CapabilityScopeMatcher.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Messaging/src/PubSubBroker.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Messaging/src/RpcChannelBroker.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Messaging/src/IpcDispatcher.cpp"
)
target_include_directories(GbxKernelMessaging PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Messaging/include"
)
target_link_libraries(GbxKernelMessaging PUBLIC
  GbxFoundation
  GbxKernelAbi
  GbxKernelArchitecture
  GbxKernelProcess
)

add_library(GbxKernelVfs STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/PathNormalizer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/MountTable.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/VfsRouter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/VfsRouterOps.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/LittleFsMetadata.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/LittleFsFileIo.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/LittleFsVolume.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/Fat32Format.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/Fat32LfnCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/Fat32Directory.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/Fat32FileIo.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/src/Fat32FileSystem.cpp"
)
target_include_directories(GbxKernelVfs PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/VirtualFileSystem/include"
)
target_link_libraries(GbxKernelVfs PUBLIC
  GbxFoundation
  GbxHardwareAbstract
  GbxKernelAbi
  GbxKernelMemory
  GbxKernelProcess
  GbxKernelMessaging
)

add_library(GbxKernelCore STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Core/src/WorldCallTable.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/ProcessManagement/src/SystemCallDispatcher.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Core/src/MinidumpCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Core/src/MinidumpWriter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Core/src/DualCoreWatchdog.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Core/src/WorldCallGate.cpp"
)
target_include_directories(GbxKernelCore PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Core/include"
)
target_link_libraries(GbxKernelCore PUBLIC
  GbxFoundation
  GbxMemoryManagement
  GbxKernelAbi
  GbxKernelArchitecture
  GbxDevicesInterfaces
  GbxKernelMemory
  GbxKernelProcess
  GbxKernelImageLoader
  GbxKernelMessaging
  GbxKernelVfs
)

# ---------------------------------------------------------------------------
# Layer 2 — Working C++20 Platform Libraries (Api/*)
# Strict visibility invariant: link ONLY GbxFoundation, GbxCoroutines, and
# lower-level GbxApi* — NEVER GbxKernel*, GbxHardware*, or GbxDevices*!
# ---------------------------------------------------------------------------
add_library(GbxApiSystem STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/System/src/SystemRuntime.cpp"
)
target_include_directories(GbxApiSystem PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/System/include"
)
target_link_libraries(GbxApiSystem PUBLIC GbxFoundation GbxCoroutines)

add_library(GbxApiIpc STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Ipc/src/IpcRuntime.cpp"
)
target_include_directories(GbxApiIpc PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Ipc/include"
)
target_link_libraries(GbxApiIpc PUBLIC GbxFoundation GbxCoroutines GbxApiSystem)

add_library(GbxApiStorage STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Storage/src/StorageRuntime.cpp"
)
target_include_directories(GbxApiStorage PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Storage/include"
)
target_link_libraries(GbxApiStorage PUBLIC GbxFoundation GbxCoroutines GbxApiSystem GbxApiIpc)

add_library(GbxApiGraphics STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Graphics/src/Rgb565Canvas.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Graphics/src/GlyphAtlas.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Graphics/src/E72Renderer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Graphics/src/E72TextRenderer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Graphics/src/QrCodeEncoder.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Graphics/src/QrCodeRenderer.cpp"
)
target_include_directories(GbxApiGraphics PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Graphics/include"
)
target_link_libraries(GbxApiGraphics PUBLIC GbxFoundation GbxCoroutines GbxApiSystem)

add_library(GbxApiInput STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Input/src/InputNormalizer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Input/src/TouchGestureRecognizer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Input/src/Utf8LineEditor.cpp"
)
target_include_directories(GbxApiInput PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Input/include"
)
target_link_libraries(GbxApiInput PUBLIC GbxFoundation GbxCoroutines GbxApiSystem GbxApiGraphics)

add_library(GbxApiUserInterface STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/ThemePalette.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/StatusBarRenderer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/FocusListWidget.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiFastRender.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiGestureRouter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiGestureHitTest.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiLayoutEngine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiRenderPipeline.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiWidgetsChrome.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiWidgetsExtra.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiWidgetsE72.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiWidgetsVoice.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiWidgetsMaps.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiWidgetsMenus.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiWidgetsApps.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/src/UiWidgetsViewports.cpp"
)
target_include_directories(GbxApiUserInterface PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/include"
)
target_link_libraries(GbxApiUserInterface PUBLIC GbxFoundation GbxApiGraphics GbxApiInput)

add_library(GbxApiPower INTERFACE)
target_include_directories(GbxApiPower INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Power/include"
)
target_link_libraries(GbxApiPower INTERFACE GbxFoundation GbxCoroutines GbxApiSystem GbxApiIpc)

add_library(GbxApiSecurity STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/CryptoBackendHook.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/Sha1Engine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/Sha256Engine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/HmacEngine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/Aes256Cipher.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/EntropyMonitor.cpp"
)
target_include_directories(GbxApiSecurity PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/include"
)
target_link_libraries(GbxApiSecurity PUBLIC
  GbxFoundation
  GbxCoroutines
  GbxApiSystem
  GbxApiIpc
  GbxApiStorage
  GbxApiInput
)

add_library(GbxApiApplication INTERFACE)
target_include_directories(GbxApiApplication INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Application/include"
)
target_link_libraries(GbxApiApplication INTERFACE
  GbxFoundation
  GbxCoroutines
  GbxApiSystem
  GbxApiIpc
  GbxApiStorage
  GbxApiGraphics
  GbxApiInput
  GbxApiUserInterface
  GbxApiPower
  GbxApiSecurity
)

add_library(GbxApiMeshRadio STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshChannelCoreCrypto.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshChannelCrypto.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshCoreCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshtasticCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshtasticProtoCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/DuplicateFilter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshNodeDirectory.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/AckTracker.cpp"
)
target_include_directories(GbxApiMeshRadio PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/include"
)
target_link_libraries(GbxApiMeshRadio PUBLIC
  GbxFoundation
  GbxCoroutines
  GbxApiSystem
  GbxApiIpc
  GbxApiSecurity
)

add_library(GbxApiNavigation INTERFACE)
target_include_directories(GbxApiNavigation INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Navigation/include"
)
target_link_libraries(GbxApiNavigation INTERFACE
  GbxFoundation
  GbxCoroutines
  GbxApiSystem
  GbxApiIpc
  GbxApiStorage
  GbxApiGraphics
  GbxApiMeshRadio
)

add_library(GbxApiNetworking STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/BareMetalArp.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/BareMetalDhcpDns.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/BareMetalNetif.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/BareMetalTcpEngine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/RadioOsiShim.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/DnsWireCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/HttpWireCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/Tls13Handshake.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/Tls13KeySchedule.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/TlsPinValidator.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/TlsRecordSession.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/src/X25519Agreement.cpp"
)
target_include_directories(GbxApiNetworking PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/include"
)
target_link_libraries(GbxApiNetworking PUBLIC
  GbxFoundation
  GbxCoroutines
  GbxApiSystem
  GbxApiIpc
  GbxApiStorage
  GbxApiSecurity
)

add_library(GbxApiMedia INTERFACE)
target_include_directories(GbxApiMedia INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Media/include"
)
target_link_libraries(GbxApiMedia INTERFACE
  GbxFoundation
  GbxCoroutines
  GbxApiSystem
  GbxApiIpc
  GbxApiStorage
  GbxApiPower
)

add_library(GbxApiHardwareIo INTERFACE)
target_include_directories(GbxApiHardwareIo INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/HardwareIo/include"
)
target_link_libraries(GbxApiHardwareIo INTERFACE
  GbxFoundation
  GbxCoroutines
  GbxApiSystem
  GbxApiIpc
  GbxApiStorage
)

add_library(GbxApiCompanion STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Companion/src/BridgeFrameCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Companion/src/BridgeMessageCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Companion/src/CborMiniCodec.cpp"
)
target_include_directories(GbxApiCompanion PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Api/Companion/include"
)
target_link_libraries(GbxApiCompanion PUBLIC
  GbxFoundation
  GbxCoroutines
  GbxApiSystem
  GbxApiIpc
  GbxApiStorage
  GbxApiSecurity
  GbxApiNetworking
)

set(GBX_ALL_API_TARGETS
  GbxApiSystem
  GbxApiIpc
  GbxApiStorage
  GbxApiGraphics
  GbxApiInput
  GbxApiUserInterface
  GbxApiApplication
  GbxApiPower
  GbxApiMeshRadio
  GbxApiNavigation
  GbxApiNetworking
  GbxApiSecurity
  GbxApiMedia
  GbxApiHardwareIo
  GbxApiCompanion
)

# ---------------------------------------------------------------------------
# Layer 3 — Operating System Environment Daemons (Environment/*)
# Strict visibility: links ONLY Api/* + Foundation + Coroutines
# ---------------------------------------------------------------------------
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/minimp3"
                 "${CMAKE_BINARY_DIR}/ThirdParty/minimp3")

add_library(GbxEnvironment STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/DisplayCompositor/src/FrameCompositor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/DisplayCompositor/src/LiveCompositorRuntime.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/InputMethodService/src/ImeRouter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/InputMethodService/src/ImeRouterActions.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/InputMethodService/src/SystemClipboard.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/InputMethodService/src/KeyboardBacklightController.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/CompanionSyncService/src/OfflineOutboxStore.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/CompanionSyncService/src/OutboxDiskPersistence.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/CompanionSyncService/src/BurstSyncFsm.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/CompanionSyncService/src/AiSyncBackend.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/CompanionSyncService/src/MailSyncBackend.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/CompanionSyncService/src/RssSyncBackend.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/CompanionSyncService/src/SshDiagBackend.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/CompanionSyncService/src/SyncSessionClient.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/CompanionSyncService/src/TelegramSyncBackend.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/SecurityVaultService/src/KeymasterStore.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/SecurityVaultService/src/KeymasterPersistence.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NetworkManager/src/WifiBurstFsm.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NetworkManager/src/WifiNetworkController.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NetworkManager/src/WifiProfileVault.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/MeshRadioService/src/VirtualLoraPipe.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/MeshRadioService/src/MeshRelayEngine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/MeshRadioService/src/MeshRelayRx.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/MeshRadioService/src/MeshStackPersister.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/MeshRadioService/src/MeshStorageAdapter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/MeshRadioService/src/MeshDaemon.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/MeshRadioService/src/MeshDaemonRx.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/InitSupervisor/src/InitSupervisorLoop.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/InitSupervisor/src/LiveDaemonSupervisor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NotificationCenterService/src/NotificationRouter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NotificationCenterService/src/LiveNotificationHub.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/PackageRegistryService/src/PackageRegistryIndex.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/PackageRegistryService/src/LivePackageScanner.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/PowerProfileService/src/PowerGovernor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/PowerProfileService/src/PowerProfileManager.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/SettingsBrokerService/src/SettingsStore.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/SettingsBrokerService/src/PersistentSettingsRepository.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/SettingsBrokerService/src/PersistentSettingsCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/SettingsBrokerService/src/WallClockManager.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/SettingsBrokerService/src/WallClockCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/StorageMountService/src/StorageMountBroker.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/StorageMountService/src/StoragePersistenceCoordinator.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/AudioMixerService/src/AudioMixerEngine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/AudioMixerService/src/WavCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/AudioMixerService/src/FlacSubframe.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/AudioMixerService/src/FlacDecoder.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/AudioMixerService/src/Mp3StreamDecoder.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/AudioMixerService/src/ToneSynthesizer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/AudioMixerService/src/VoiceRecorderEngine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NavigationService/src/NavigationBroker.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NavigationService/src/GnssStreamBridge.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NavigationService/src/GpxTrackLogger.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NavigationService/src/GbtTileReader.cpp"
)
target_include_directories(GbxEnvironment PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/AudioMixerService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/CompanionSyncService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/DisplayCompositor/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/InitSupervisor/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/InputMethodService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/MeshRadioService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NavigationService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NetworkManager/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/NotificationCenterService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/PackageRegistryService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/PowerProfileService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/SecurityVaultService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/SettingsBrokerService/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Environment/StorageMountService/include"
)
target_link_libraries(GbxEnvironment PUBLIC
  GbxFoundation
  GbxCoroutines
  ${GBX_ALL_API_TARGETS}
)
target_link_libraries(GbxEnvironment PRIVATE
  GbxThirdPartyMiniMp3
)

# ---------------------------------------------------------------------------
# Layer 4 — World1 Applications (Applications/*)
# Strict visibility: links ONLY Api/* + Foundation + Coroutines
# ---------------------------------------------------------------------------
add_library(GbxApplications STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/AiAssistant/src/AiSessionCheckpoint.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/AiAssistant/src/AiSessionModel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/BookReader/src/BookReaderEngine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/BookReader/src/BookStreamSession.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/BookReader/src/BookStreamNavigation.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/BookReader/src/EpubStreamReader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/BookReader/src/EpubSpine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Emulators/src/Chip8Vm.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Emulators/src/EmulatorLiveRuntime.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Emulators/src/EmulatorAudio.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Emulators/src/GameBoyVm.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Emulators/src/NesVm.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Emulators/src/ZMachineVm.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/E72Animator.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/E72HomeViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/E72MenuViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/E72PopupViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShell.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellRender.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellDamage.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellSecurity.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellOobe.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellActions.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellCommsTime.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellCalcInput.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellTouch.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellTouchUi.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellTouchMotion.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellBooksTabs.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellBooksView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellTerminalNodes.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellCalcClockViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellCoreViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellEmulatorViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellEmulatorBrowser.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellEmulatorSave.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellEmulatorSession.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellGameSession.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellFeedViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellMailView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellMapsTabs.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellMapsView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellMapsLists.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellMapsActions.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellMediaTabs.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellMediaView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellMediaLibrary.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellMediaControls.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellMessagingViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellPimActions.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellPimCalendar.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellPimContacts.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellPimEditor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellPimNotesTasks.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellPimView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellPocketViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellRssAiViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellSystemViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellTelegramView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellTelegramInput.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellTelegramQr.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellLiveSync.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellUtilityViews.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellSettingsView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellWifiView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellVaultView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellPolicy.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellVaultAuth.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellVaultEditor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/src/DesktopShellVaultRender.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/FileManager/src/FileBrowserCheckpoint.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/FileManager/src/FileBrowserModel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Launcher/src/LauncherModel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/MailClient/src/MailInboxCheckpoint.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/MailClient/src/MailInboxModel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/MediaPlayer/src/MediaDeckModel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/MediaPlayer/src/MediaLiveAudioBinding.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/MediaPlayer/src/MediaMemoBinding.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/MeshCommunicator/src/MeshChatController.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/NativeGames/src/ArcadeGameEngine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/OfflineMaps/src/MapTileViewer.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/OfflineMaps/src/MapPinStorage.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/OfflineMaps/src/GpxTrackBrowser.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/PocketPim/src/PimCheckpoint.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/PocketPim/src/PimNotebookModel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Profiles/src/ProfileSwitcherModel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Roguelike/src/DungeonEngine.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/RssReader/src/RssFeedCheckpoint.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/RssReader/src/RssFeedStore.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/SecurityVault/src/TotpVaultCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/SecurityVault/src/KdbxStream.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/SecurityVault/src/TotpVaultAuth.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/SecurityVault/src/VaultStore.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/SecurityVault/src/TotpVaultModel.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/SecurityVault/src/TotpSha512.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/SecurityVault/src/TotpVaultPersistence.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/SecurityVault/src/KdbxXml.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/SecurityVault/src/KdbxCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Shell/src/ShellCheckpoint.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Shell/src/ShellCommandRunner.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/TelegramCommunicator/src/TelegramChatCodec.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/TelegramCommunicator/src/TelegramChatController.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Terminal/src/Vt100TerminalCore.cpp"
)
target_include_directories(GbxApplications PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/AiAssistant/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/BookReader/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/DesktopShell/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Emulators/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/FileManager/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Launcher/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/MailClient/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/MediaPlayer/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/MeshCommunicator/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/NativeGames/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/OfflineMaps/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/PocketPim/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Profiles/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Roguelike/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/RssReader/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/SecurityVault/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Shell/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/TelegramCommunicator/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/Applications/Terminal/include"
)
target_link_libraries(GbxApplications PUBLIC
  GbxFoundation
  GbxCoroutines
  ${GBX_ALL_API_TARGETS}
)

# ---------------------------------------------------------------------------
# Host Target — Simulator (`gbx_sim`) & ASan/UBSan CTest Suite (`Tests/`)
# ---------------------------------------------------------------------------
if(GEARBOX_TARGET STREQUAL "host")
  add_library(GbxHostSystemRuntime STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostSystemRuntime.cpp"
  )
  target_link_libraries(GbxHostSystemRuntime PUBLIC GbxApiSystem)

  add_library(GbxSystemImageHost STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckKernelRuntime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckKernelHooks.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckStorageClock.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckStorageAdapters.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckLiveServices.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckServiceHelpers.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckPowerSupervisor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckRadioAudioPump.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckAudioCodecPump.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckBridgeSyncPump.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckBridgeSyncCodec.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckBridgeSyncTx.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWifiLinkPump.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeCore.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeLifecycle.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeSystem.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeComms.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeCommsSync.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeMapMedia.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckDaemonExecutor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckDaemonExecutorApps.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckDaemonExecutorIo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckKernelIpcBridge.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckSyscallDispatcher.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckNetToolClient.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckNetToolHttp.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckOsServices.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/SocBringup.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/SocBringupExtMem.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/PowerControlEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/BatteryAdcEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/BatteryCalibrationEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/HardwareBringup.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckTaskPort.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckKernelInterrupts.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckRadioService.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckAudioTags.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckVoiceCapture.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWifiLease.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckBridgeOutbox.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckBridgeTransport.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellNetwork.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellQueries.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellHttp.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckMapStorage.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWorld1.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWorld1Files.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWorld1Messages.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWorld1Sync.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWorld1Lifecycle.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/PeripheralPowerEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789Control.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789Dma.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/InputTDeck.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/InputTDeckEdgeI2c.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/TouchGt911.cpp"
  )
  target_include_directories(GbxSystemImageHost PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/include"
  )
  target_link_libraries(GbxSystemImageHost PUBLIC
    GbxKernelCore
    GbxDeviceLilygoTDeckPlus
    GbxApplications
    GbxEnvironment
    GbxHardwareRealizations
    GbxBootloader
    GbxHostSystemRuntime
  )

  add_executable(gbx_sim
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/SimulatorMain.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/SimulatorParityCheck.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/SimulatorSdl2Frontend.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/SimulatorSdl2Input.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/SimulatorBootInput.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostOsRuntime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostOsRuntimeTick.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostAudioBridge.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostPosixBridgeTransport.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostPosixBridgeIo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostBootModeRunner.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostBootSdOta.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostBootAdapters.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostRadioGnssBridge.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostSdImporter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostSshTerminalPort.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostStorageBackends.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostRtcBootMocks.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostNetworkCallbacks.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostDirectoryBlockBackend.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/PpmFrameExporter.cpp"
  )
  target_include_directories(gbx_sim PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/include"
  )
  target_link_libraries(gbx_sim PRIVATE
    GbxMemoryManagement
    GbxDeviceHostSimulator
    GbxSystemImageHost
    GbxApiGraphics
    GbxApiInput
    GbxApiUserInterface
    GbxApiMeshRadio
  )

  set(GBX_SDL2_FOUND FALSE)
  if(GEARBOX_ENABLE_SDL2)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(SDL2 QUIET IMPORTED_TARGET sdl2)
      if(SDL2_FOUND)
        target_link_libraries(gbx_sim PRIVATE PkgConfig::SDL2)
        target_compile_definitions(gbx_sim PRIVATE GEARBOX_HAVE_SDL2=1)
        set(GBX_SDL2_FOUND TRUE)
      endif()
    endif()
    if(NOT GBX_SDL2_FOUND)
      find_package(SDL2 QUIET)
      if(SDL2_FOUND)
        if(TARGET SDL2::SDL2)
          target_link_libraries(gbx_sim PRIVATE SDL2::SDL2)
        else()
          target_include_directories(gbx_sim PRIVATE ${SDL2_INCLUDE_DIRS})
          target_link_libraries(gbx_sim PRIVATE ${SDL2_LIBRARIES})
        endif()
        target_compile_definitions(gbx_sim PRIVATE GEARBOX_HAVE_SDL2=1)
        set(GBX_SDL2_FOUND TRUE)
      endif()
    endif()
  endif()
  message(STATUS "Gearbox6 Host Simulator: SDL2=${GBX_SDL2_FOUND}, Sanitizers=${GEARBOX_ENABLE_SANITIZERS}")

  enable_testing()

  add_executable(TestFoundationCore "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestFoundationCore.cpp")
  target_link_libraries(TestFoundationCore PRIVATE GbxFoundation)
  add_test(NAME TestFoundationCore COMMAND TestFoundationCore)

  add_executable(TestFoundationCodec "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestFoundationCodec.cpp")
  target_link_libraries(TestFoundationCodec PRIVATE GbxFoundation)
  add_test(NAME TestFoundationCodec COMMAND TestFoundationCodec)

  add_executable(TestCoroutinesMemory "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestCoroutinesMemory.cpp")
  target_link_libraries(TestCoroutinesMemory PRIVATE GbxCoroutines GbxMemoryManagement)
  add_test(NAME TestCoroutinesMemory COMMAND TestCoroutinesMemory)

  add_executable(TestKernelInvariants "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestKernelInvariants.cpp")
  target_link_libraries(TestKernelInvariants PRIVATE GbxKernelCore GbxBootloader)
  add_test(NAME TestKernelInvariants COMMAND TestKernelInvariants)

  add_executable(TestApiLayers "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestApiLayers.cpp")
  target_link_libraries(TestApiLayers PRIVATE GbxEnvironment GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestApiLayers COMMAND TestApiLayers)

  add_executable(TestHostSimulator
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestHostSimulator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/HostDirectoryBlockBackend.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/src/PpmFrameExporter.cpp"
  )
  target_include_directories(TestHostSimulator PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Simulator/include"
  )
  target_link_libraries(TestHostSimulator PRIVATE GbxFoundation GbxHardwareAbstract GbxDeviceHostSimulator)
  add_test(NAME TestHostSimulator COMMAND TestHostSimulator)

  add_executable(TestKernelMemory "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestKernelMemory.cpp")
  target_link_libraries(TestKernelMemory PRIVATE GbxKernelMemory)
  add_test(NAME TestKernelMemory COMMAND TestKernelMemory)

  add_executable(TestKernelScheduler "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestKernelScheduler.cpp")
  target_link_libraries(TestKernelScheduler PRIVATE GbxKernelProcess GbxCoroutines)
  add_test(NAME TestKernelScheduler COMMAND TestKernelScheduler)

  add_executable(TestKernelIpcVfs "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestKernelIpcVfs.cpp")
  target_link_libraries(TestKernelIpcVfs PRIVATE GbxKernelMessaging GbxKernelVfs)
  add_test(NAME TestKernelIpcVfs COMMAND TestKernelIpcVfs)

  add_executable(TestHardwareHal "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestHardwareHal.cpp")
  target_link_libraries(TestHardwareHal PRIVATE
    GbxHardwareControllers
    GbxDeviceLilygoTDeckPlus
    GbxDeviceLilygoTDeckStandard
  )
  add_test(NAME TestHardwareHal COMMAND TestHardwareHal)

  add_executable(TestImageLoaderIsolation "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestImageLoaderIsolation.cpp")
  target_link_libraries(TestImageLoaderIsolation PRIVATE GbxKernelImageLoader GbxKernelCore)
  add_test(NAME TestImageLoaderIsolation COMMAND TestImageLoaderIsolation)

  add_executable(TestUiKitRuntime "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestUiKitRuntime.cpp")
  target_link_libraries(TestUiKitRuntime PRIVATE GbxEnvironment GbxHostSystemRuntime)
  add_test(NAME TestUiKitRuntime COMMAND TestUiKitRuntime)

  add_executable(TestCompanionSync "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestCompanionSync.cpp")
  target_link_libraries(TestCompanionSync PRIVATE GbxEnvironment GbxApiCompanion)
  add_test(NAME TestCompanionSync COMMAND TestCompanionSync)

  add_executable(TestCryptoKeymaster "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestCryptoKeymaster.cpp")
  target_link_libraries(TestCryptoKeymaster PRIVATE GbxEnvironment GbxApiSecurity)
  add_test(NAME TestCryptoKeymaster COMMAND TestCryptoKeymaster)

  add_executable(TestNetworkStack "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestNetworkStack.cpp")
  target_link_libraries(TestNetworkStack PRIVATE GbxEnvironment GbxApiNetworking)
  add_test(NAME TestNetworkStack COMMAND TestNetworkStack)

  add_executable(TestMeshDaemon "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestMeshDaemon.cpp")
  target_link_libraries(TestMeshDaemon PRIVATE GbxEnvironment GbxApiMeshRadio)
  add_test(NAME TestMeshDaemon COMMAND TestMeshDaemon)

  add_executable(TestPlatformCoreServices "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestPlatformCoreServices.cpp")
  target_link_libraries(TestPlatformCoreServices PRIVATE GbxEnvironment GbxApiSystem GbxApiIpc GbxApiStorage GbxHostSystemRuntime)
  add_test(NAME TestPlatformCoreServices COMMAND TestPlatformCoreServices)

  add_executable(TestPlatformAuxServices "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestPlatformAuxServices.cpp")
  target_link_libraries(TestPlatformAuxServices PRIVATE GbxEnvironment GbxFoundation)
  add_test(NAME TestPlatformAuxServices COMMAND TestPlatformAuxServices)

  add_executable(TestAppsCoreWave1A "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestAppsCoreWave1A.cpp")
  target_link_libraries(TestAppsCoreWave1A PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestAppsCoreWave1A COMMAND TestAppsCoreWave1A)
  set_tests_properties(TestAppsCoreWave1A PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

  add_executable(TestAppsMessengersWave1B "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestAppsMessengersWave1B.cpp")
  target_link_libraries(TestAppsMessengersWave1B PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestAppsMessengersWave1B COMMAND TestAppsMessengersWave1B)

  add_executable(TestAppsInfoAiWave1C "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestAppsInfoAiWave1C.cpp")
  target_link_libraries(TestAppsInfoAiWave1C PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestAppsInfoAiWave1C COMMAND TestAppsInfoAiWave1C)

  add_executable(TestAppsPocketWave2A "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestAppsPocketWave2A.cpp")
  target_link_libraries(TestAppsPocketWave2A PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestAppsPocketWave2A COMMAND TestAppsPocketWave2A)

  add_executable(TestAppsVaultMediaWave2B "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestAppsVaultMediaWave2B.cpp")
  target_link_libraries(TestAppsVaultMediaWave2B PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestAppsVaultMediaWave2B COMMAND TestAppsVaultMediaWave2B)

  add_executable(TestAppsGamesWave2C "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestAppsGamesWave2C.cpp")
  target_link_libraries(TestAppsGamesWave2C PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestAppsGamesWave2C COMMAND TestAppsGamesWave2C)

  add_executable(TestBootloaderRecovery "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestBootloaderRecovery.cpp")
  target_link_libraries(TestBootloaderRecovery PRIVATE GbxBootloader GbxFoundation)
  add_test(NAME TestBootloaderRecovery COMMAND TestBootloaderRecovery)

  add_executable(TestBootloaderFastboot "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestBootloaderFastboot.cpp")
  target_link_libraries(TestBootloaderFastboot PRIVATE GbxBootloader GbxFoundation)
  add_test(NAME TestBootloaderFastboot COMMAND TestBootloaderFastboot)

  add_executable(TestSocBringup
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestSocBringup.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/SocBringup.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/SocBringupExtMem.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Applications/World1Entry/GbxAppStub.cpp"
  )
  target_include_directories(TestSocBringup PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/include"
  )
  target_link_libraries(TestSocBringup PRIVATE GbxBootloader GbxFoundation)
  add_test(NAME TestSocBringup COMMAND TestSocBringup)

  add_executable(TestEmulatorsSuite "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestEmulatorsSuite.cpp")
  target_link_libraries(TestEmulatorsSuite PRIVATE GbxApplications GbxFoundation)
  add_test(NAME TestEmulatorsSuite COMMAND TestEmulatorsSuite)

  add_executable(TestEsp32S3HalDrivers "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestEsp32S3HalDrivers.cpp")
  target_link_libraries(TestEsp32S3HalDrivers PRIVATE GbxHardwareRealizations GbxFoundation)
  add_test(NAME TestEsp32S3HalDrivers COMMAND TestEsp32S3HalDrivers)

  add_executable(TestDesktopShell "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestDesktopShell.cpp")
  target_link_libraries(TestDesktopShell PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestDesktopShell COMMAND TestDesktopShell)

  add_executable(TestVisualRegression "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestVisualRegression.cpp")
  target_link_libraries(TestVisualRegression PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestVisualRegression COMMAND TestVisualRegression)
  add_executable(TestVaultLive "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestVaultLive.cpp")
  target_link_libraries(TestVaultLive PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestVaultLive COMMAND TestVaultLive)

  add_executable(TestFrameTiming "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestFrameTiming.cpp")
  target_include_directories(TestFrameTiming PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/include")
  target_link_libraries(TestFrameTiming PRIVATE GbxApplications GbxHostSystemRuntime
    GbxHardwareRealizations GbxBootloader)
  add_test(NAME TestFrameTiming COMMAND TestFrameTiming)
  add_executable(TestLiveGames "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestLiveGames.cpp")
  target_link_libraries(TestLiveGames PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestLiveGames COMMAND TestLiveGames)

  foreach(pim_test IN ITEMS TestPocketPimCrud TestPocketPimShell)
    add_executable(${pim_test} "${CMAKE_CURRENT_SOURCE_DIR}/Tests/${pim_test}.cpp")
    target_link_libraries(${pim_test} PRIVATE GbxApplications GbxHostSystemRuntime)
    add_test(NAME ${pim_test} COMMAND ${pim_test})
  endforeach()

  add_executable(TestDesktopActions "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestDesktopActions.cpp")
  target_link_libraries(TestDesktopActions PRIVATE GbxApiInput GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestDesktopActions COMMAND TestDesktopActions)
  add_executable(TestQrCodeEncoder "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestQrCodeEncoder.cpp")
  target_link_libraries(TestQrCodeEncoder PRIVATE GbxApiGraphics GbxFoundation)
  add_test(NAME TestQrCodeEncoder COMMAND TestQrCodeEncoder)

  add_executable(TestZeroFakeLiveMode "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestZeroFakeLiveMode.cpp")
  target_link_libraries(TestZeroFakeLiveMode PRIVATE GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestZeroFakeLiveMode COMMAND TestZeroFakeLiveMode)

  add_executable(TestTouchGestures "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestTouchGestures.cpp")
  target_link_libraries(TestTouchGestures PRIVATE GbxApiInput GbxApplications GbxHostSystemRuntime)
  add_test(NAME TestTouchGestures COMMAND TestTouchGestures)

  add_executable(TestStage0ImeUi "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage0ImeUi.cpp")
  target_link_libraries(TestStage0ImeUi PRIVATE GbxApplications GbxEnvironment GbxHostSystemRuntime)
  add_test(NAME TestStage0ImeUi COMMAND TestStage0ImeUi)

  add_executable(TestAstra1to1Scrolling "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestAstra1to1Scrolling.cpp")
  target_link_libraries(TestAstra1to1Scrolling PRIVATE GbxApplications GbxApiInput GbxHostSystemRuntime)
  add_test(NAME TestAstra1to1Scrolling COMMAND TestAstra1to1Scrolling)

  add_executable(TestPowerAutonomy
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestPowerAutonomy.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/PowerControlEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/BatteryAdcEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/BatteryCalibrationEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/PeripheralPowerEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789Control.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789Dma.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/InputTDeck.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/InputTDeckEdgeI2c.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/TouchGt911.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/HardwareBringup.cpp"
  )
  target_include_directories(TestPowerAutonomy PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/include"
  )
  target_link_libraries(TestPowerAutonomy PRIVATE
    GbxBootloader
    GbxHardwareRealizations
    GbxEnvironment
    GbxApplications
    GbxHostSystemRuntime
  )
  add_test(NAME TestPowerAutonomy COMMAND TestPowerAutonomy)

  add_executable(TestKernelProgress "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestKernelProgress.cpp")
  target_link_libraries(TestKernelProgress PRIVATE GbxKernelCore GbxHardwareRealizations)
  add_test(NAME TestKernelProgress COMMAND TestKernelProgress)

  add_executable(TestStage2XtensaDualCore
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage2XtensaDualCore.cpp"
  )
  target_link_libraries(TestStage2XtensaDualCore PRIVATE GbxKernelCore)
  add_test(NAME TestStage2XtensaDualCore COMMAND TestStage2XtensaDualCore)

  add_executable(TestStage0HardwareBringup
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage0HardwareBringup.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/SocBringup.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/SocBringupExtMem.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/PowerControlEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/BatteryAdcEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/BatteryCalibrationEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789Control.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789Dma.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/InputTDeck.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/InputTDeckEdgeI2c.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/TouchGt911.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/HardwareBringup.cpp"
  )
  target_include_directories(TestStage0HardwareBringup PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/include"
  )
  target_link_libraries(TestStage0HardwareBringup PRIVATE GbxBootloader GbxFoundation)
  add_test(NAME TestStage0HardwareBringup COMMAND TestStage0HardwareBringup)

  add_executable(TestStage6SecurityOta
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage6SecurityOta.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/ImageChainloader.cpp"
  )
  target_include_directories(TestStage6SecurityOta PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/include"
  )
  target_link_libraries(TestStage6SecurityOta PRIVATE
    GbxHardwareRealizations
    GbxApiSecurity
    GbxEnvironment
    GbxApplications
    GbxBootloader
    GbxHostSystemRuntime
  )
  add_test(NAME TestStage6SecurityOta COMMAND TestStage6SecurityOta)

  add_executable(TestStage6CryptoFatLfn
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage6CryptoFatLfn.cpp"
  )
  target_include_directories(TestStage6CryptoFatLfn PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/include"
  )
  target_link_libraries(TestStage6CryptoFatLfn PRIVATE GbxBootloader GbxFoundation)
  add_test(NAME TestStage6CryptoFatLfn COMMAND TestStage6CryptoFatLfn)

  add_executable(TestStage1StorageClock
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage1StorageClock.cpp"
  )
  target_link_libraries(TestStage1StorageClock PRIVATE
    GbxHardwareRealizations
    GbxKernelVfs
    GbxEnvironment
    GbxFoundation
  )
  add_test(NAME TestStage1StorageClock COMMAND TestStage1StorageClock)

  add_executable(TestPeripheralRecovery "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestPeripheralRecovery.cpp")
  target_link_libraries(TestPeripheralRecovery PRIVATE GbxHardwareRealizations GbxEnvironment GbxFoundation)
  add_test(NAME TestPeripheralRecovery COMMAND TestPeripheralRecovery)

  add_executable(TestStage4Peripherals
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage4Peripherals.cpp"
  )
  target_link_libraries(TestStage4Peripherals PRIVATE
    GbxHardwareRealizations
    GbxEnvironment
    GbxApiUserInterface
    GbxFoundation
  )
  add_test(NAME TestStage4Peripherals COMMAND TestStage4Peripherals)

  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_FOUND)
    add_test(NAME TestCompanionBridgeE2E
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/CompanionBridge/test_bridge_e2e.py"
    )
  endif()

  add_executable(TestWorld1Packages Tests/TestWorld1Packages.cpp)
  target_link_libraries(TestWorld1Packages PRIVATE GbxKernelImageLoader)
  file(GLOB _world1_manifests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Applications/*/manifest.json")
  add_test(NAME TestWorld1Packages COMMAND TestWorld1Packages ${_world1_manifests})

  add_executable(TestStage2GbxLoaderMmu
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage2GbxLoaderMmu.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Applications/World1Entry/GbxWorld1Entry.cpp"
  )
  target_link_libraries(TestStage2GbxLoaderMmu PRIVATE
    GbxKernelImageLoader
    GbxKernelCore
    GbxKernelMemory
    GbxKernelArchitecture
    GbxEnvironment
    GbxFoundation
    GbxApiGraphics
  )
  add_test(NAME TestStage2GbxLoaderMmu COMMAND TestStage2GbxLoaderMmu)

  add_executable(TestStage3Comms
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage3Comms.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage3CommsNet.cpp"
  )
  target_link_libraries(TestStage3Comms PRIVATE
    GbxHardwareRealizations
    GbxEnvironment
    GbxApiMeshRadio
    GbxApiNetworking
    GbxApiCompanion
    GbxApiSecurity
    GbxFoundation
  )
  add_test(NAME TestStage3Comms COMMAND TestStage3Comms)

  add_executable(TestWifiBlobOsiV9
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestWifiBlobOsiV9.cpp"
  )
  target_link_libraries(TestWifiBlobOsiV9 PRIVATE
    GbxHardwareRealizations
    GbxKernelArchitecture
    GbxFoundation
  )
  add_test(NAME TestWifiBlobOsiV9 COMMAND TestWifiBlobOsiV9)

  add_test(NAME SimulatorHeadlessSmoke COMMAND gbx_sim --headless --smoke-test)
  add_test(NAME SimulatorHostParityCheck COMMAND gbx_sim --parity-check --state-dir /tmp/gbx_host_parity_test)

  foreach(test_name IN ITEMS TestBookStreaming TestOfflineMapsStorage)
    add_executable(${test_name} "${CMAKE_CURRENT_SOURCE_DIR}/Tests/${test_name}.cpp")
    target_link_libraries(${test_name} PRIVATE GbxApplications GbxHostSystemRuntime)
    add_test(NAME ${test_name} COMMAND ${test_name})
  endforeach()

  add_executable(TestStage4AudioMedia "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage4AudioMedia.cpp")
  target_link_libraries(TestStage4AudioMedia PRIVATE GbxApplications GbxHardwareRealizations GbxHostSystemRuntime)
  add_test(NAME TestStage4AudioMedia COMMAND TestStage4AudioMedia)

  add_executable(TestStage4AppsLiveWiring
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestStage4AppsLiveWiring.cpp"
  )
  target_link_libraries(TestStage4AppsLiveWiring PRIVATE GbxApplications GbxFoundation GbxHostSystemRuntime)
  add_test(NAME TestStage4AppsLiveWiring COMMAND TestStage4AppsLiveWiring)

  add_executable(TestOsFullWiring
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestOsFullWiring.cpp"
  )
  target_link_libraries(TestOsFullWiring PRIVATE GbxSystemImageHost)
  add_test(NAME TestOsFullWiring COMMAND TestOsFullWiring)

  add_executable(TestWave3IntegrationSoak
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestWave3IntegrationSoak.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestWorld1Lifecycle.cpp"
  )
  target_link_libraries(TestWave3IntegrationSoak PRIVATE GbxSystemImageHost)
  add_test(NAME TestWave3IntegrationSoak COMMAND TestWave3IntegrationSoak)
  set(GBX_WORLD1_PACKAGE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build-esp32s3" CACHE PATH
      "Directory containing the standalone Xtensa app packages")
  set(_world1_pairs "")
  foreach(_manifest IN LISTS _world1_manifests)
    get_filename_component(_dir "${_manifest}" DIRECTORY)
    get_filename_component(_app "${_dir}" NAME)
    string(REGEX REPLACE "([a-z])([A-Z])" "\\1_\\2" _app "${_app}")
    string(TOLOWER "${_app}" _app)
    list(APPEND _world1_pairs "${_manifest}" "${GBX_WORLD1_PACKAGE_DIR}/gbx_app_${_app}.gbx")
  endforeach()
  add_test(NAME TestWorld1Lifecycle COMMAND TestWave3IntegrationSoak ${_world1_pairs})
  set_tests_properties(TestWorld1Lifecycle PROPERTIES SKIP_RETURN_CODE 77)
elseif(GEARBOX_TARGET STREQUAL "esp32s3")
  enable_language(ASM)
  target_sources(GbxKernelArchitecture PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Isa/Xtensa/src/XtensaVectors.S"
    "${CMAKE_CURRENT_SOURCE_DIR}/Kernel/Architecture/Isa/Xtensa/src/XtensaContextSwitch.S"
  )
  add_library(GbxBootloaderEsp32S3Drivers STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/HardwareBringup.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/PowerControlEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/BatteryAdcEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/BatteryCalibrationEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/PeripheralPowerEsp32S3.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/SocBringup.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/SocBringupExtMem.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/FlashStorage.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789Control.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/InputTDeck.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/InputTDeckEdgeI2c.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/TouchGt911.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/EfuseSecurity.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/ImageChainloader.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/RecoverySdSpi.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/UsbMscBotDevice.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/UsbFastbootDevice.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/UsbFastbootDescriptors.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/UsbFastbootTransfers.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/FreestandingRuntime.cpp"
  )
  target_include_directories(GbxBootloaderEsp32S3Drivers PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/include"
  )
  target_link_libraries(GbxBootloaderEsp32S3Drivers PUBLIC GbxBootloader)
  # Compile the DMA buffers per image. The diagnostic stub also holds its framebuffer in DRAM.
  target_sources(GbxBootloaderEsp32S3Drivers INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/DisplaySt7789Dma.cpp")
  set_source_files_properties(
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/FreestandingRuntime.cpp"
    PROPERTIES COMPILE_OPTIONS "-fno-tree-loop-distribute-patterns;-fno-builtin"
  )

  find_program(GBX_ESPTOOL NAMES esptool esptool.py HINTS "$ENV{HOME}/.local/bin")
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  set(GBX_LD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/ld")
  set(GBX_ESP_LINK_FLAGS "-nostdlib -nostartfiles -Wl,--gc-sections -L${GBX_LD_DIR}")

  function(gbx_add_esp32s3_image target_name entry_src ld_script)
    add_executable("${target_name}.elf" "${entry_src}")
    target_link_libraries("${target_name}.elf" PRIVATE GbxBootloaderEsp32S3Drivers ${ARGN} gcc)
    target_link_options("${target_name}.elf" PRIVATE
      -nostdlib -nostartfiles "-L${GBX_LD_DIR}" "-T${GBX_LD_DIR}/${ld_script}"
      "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/${target_name}.elf.map"
    )
    if(GBX_ESPTOOL)
      add_custom_command(
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${target_name}.bin"
        COMMAND "${GBX_ESPTOOL}" --chip esp32s3 elf2image
          --flash-mode dio --flash-freq 80m --flash-size 16MB
          -o "${CMAKE_CURRENT_BINARY_DIR}/${target_name}.bin"
          "${CMAKE_CURRENT_BINARY_DIR}/${target_name}.elf"
        DEPENDS "${target_name}.elf"
        VERBATIM
      )
      list(APPEND GBX_ESP32S3_BINS "${CMAKE_CURRENT_BINARY_DIR}/${target_name}.bin")
      set(GBX_ESP32S3_BINS "${GBX_ESP32S3_BINS}" PARENT_SCOPE)
    endif()
  endfunction()

  set(GBX_FIRMWARE_VERSION 1 CACHE STRING "Monotonic firmware version embedded in the signed kernel payload")
  if(NOT GBX_FIRMWARE_VERSION MATCHES "^[1-9][0-9]*$" OR GBX_FIRMWARE_VERSION GREATER 4294967295)
    message(FATAL_ERROR "GBX_FIRMWARE_VERSION must be a positive uint32")
  endif()
  set(GBX_ESP32S3_BINS "")
  gbx_add_esp32s3_image(gbx_stage2
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/Stage2Main.cpp"
    "esp32s3_stage2.ld")
  gbx_add_esp32s3_image(gbx_recovery
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/RecoveryMain.cpp"
    "esp32s3_recovery.ld")
  target_sources(gbx_recovery.elf PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/RecoveryAppActions.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/RecoverySdInstall.cpp"
  )
  gbx_add_esp32s3_image(gbx_kernel_stub
    "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/esp32s3/src/KernelStubMain.cpp"
    "esp32s3_kernel.ld")
  target_compile_definitions(gbx_kernel_stub.elf PRIVATE GBX_KERNEL_STUB=1)
  gbx_add_esp32s3_image(gbx_tdeck_os
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckPlusMain.cpp"
    "esp32s3_kernel.ld"
    GbxKernelCore
    GbxDeviceLilygoTDeckPlus
    GbxApplications
    GbxEnvironment
    GbxHardwareRealizations)
  set_property(TARGET gbx_tdeck_os.elf APPEND PROPERTY LINK_DEPENDS
    "${GBX_LD_DIR}/esp32s3_kernel.ld" "${GBX_LD_DIR}/esp32s3_rom_symbols.ld")
  foreach(kernel_target gbx_tdeck_os.elf gbx_kernel_stub.elf)
    target_link_options(${kernel_target} PRIVATE "-Wl,--defsym=gbx_image_version=${GBX_FIRMWARE_VERSION}")
  endforeach()
  target_sources(gbx_tdeck_os.elf PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckCore1Trampoline.S"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckKernelRuntime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckKernelHooks.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckTaskPort.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckKernelInterrupts.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckStorageClock.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckStorageAdapters.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckLiveServices.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckServiceHelpers.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckPowerSupervisor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckRadioAudioPump.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckRadioService.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckAudioCodecPump.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckAudioTags.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckVoiceCapture.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckBridgeSyncPump.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckBridgeSyncCodec.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWifiLease.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckBridgeOutbox.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckBridgeTransport.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckBridgeSyncTx.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWifiLinkPump.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeCore.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeLifecycle.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeSystem.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellNetwork.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellQueries.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellHttp.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeComms.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeCommsSync.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckShellBridgeMapMedia.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckMapStorage.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckDaemonExecutor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckDaemonExecutorApps.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckDaemonExecutorIo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWorld1.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWorld1Files.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWorld1Messages.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWorld1Sync.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckWorld1Lifecycle.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckKernelIpcBridge.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckSyscallDispatcher.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckNetToolClient.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckNetToolHttp.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage/TDeckOsServices.cpp"
  )
  target_include_directories(gbx_tdeck_os.elf PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/SystemImage"
  )

  include("${CMAKE_CURRENT_SOURCE_DIR}/Applications/World1Entry/GbxAppBuildHelper.cmake")

  set(_gbx_world1_inc_dirs
    "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Coroutines/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/System/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Ipc/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Storage/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Graphics/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Input/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/UserInterface/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Application/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Power/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Navigation/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Networking/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Media/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/HardwareIo/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Companion/include"
  )

  # Isolated PIC support objects compiled solely into standalone World1 .gbx apps
  # (never linked into gbx_tdeck_os.elf, preserving 0 B kernel DRAM/Flash overhead).
  add_library(GbxWorld1Support OBJECT
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/System/src/SystemRuntime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/System/src/World1Descriptors.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Ipc/src/IpcRuntime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Storage/src/StorageRuntime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Applications/World1Entry/GbxWorld1Runtime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/PlatformFoundationRuntime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/Crc32.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/BinaryWriter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/BinaryReader.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/AsciiText.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Libraries/Foundation/src/CheckpointEnvelope.cpp"
  )
  target_include_directories(GbxWorld1Support PRIVATE ${_gbx_world1_inc_dirs})
  target_compile_definitions(GbxWorld1Support PRIVATE GEARBOX_TARGET_ESP32S3=1)
  target_compile_options(GbxWorld1Support PRIVATE
    -std=c++20 -Os -fno-exceptions -fno-rtti -fPIC -fvisibility=hidden
    -ffunction-sections -fdata-sections -Wall -Wextra -Werror -Wpedantic -Wshadow
  )
  set_source_files_properties(
    "${CMAKE_CURRENT_SOURCE_DIR}/Applications/World1Entry/GbxWorld1Runtime.cpp"
    PROPERTIES COMPILE_OPTIONS "-fno-tree-loop-distribute-patterns;-fno-builtin"
  )

  add_library(GbxWorld1SecurityStorage OBJECT
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/Aes256Cipher.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/CryptoBackendHook.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/EntropyMonitor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/HmacEngine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/Sha1Engine.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/Security/src/Sha256Engine.cpp"
  )
  target_include_directories(GbxWorld1SecurityStorage PRIVATE ${_gbx_world1_inc_dirs})
  target_compile_definitions(GbxWorld1SecurityStorage PRIVATE GEARBOX_TARGET_ESP32S3=1)
  target_compile_options(GbxWorld1SecurityStorage PRIVATE
    -std=c++20 -Os -fno-exceptions -fno-rtti -fPIC -fvisibility=hidden
    -ffunction-sections -fdata-sections -Wall -Wextra -Werror -Wpedantic -Wshadow
  )

  add_library(GbxWorld1MeshRadio OBJECT
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/AckTracker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/DuplicateFilter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshChannelCoreCrypto.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshChannelCrypto.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshCoreCodec.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshNodeDirectory.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshtasticCodec.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Api/MeshRadio/src/MeshtasticProtoCodec.cpp"
  )
  target_include_directories(GbxWorld1MeshRadio PRIVATE ${_gbx_world1_inc_dirs})
  target_compile_definitions(GbxWorld1MeshRadio PRIVATE GEARBOX_TARGET_ESP32S3=1)
  target_compile_options(GbxWorld1MeshRadio PRIVATE
    -std=c++20 -Os -fno-exceptions -fno-rtti -fPIC -fvisibility=hidden
    -ffunction-sections -fdata-sections -Wall -Wextra -Werror -Wpedantic -Wshadow
  )

  gbx_add_world1_app(gbx_sample_app
    SOURCES
      "${CMAKE_CURRENT_SOURCE_DIR}/Applications/World1Entry/GbxAppStub.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Applications/World1Entry/GbxWorld1Entry.cpp"
    LIBS gcc
  )
  list(APPEND GBX_ESP32S3_BINS "$<TARGET_FILE:gbx_sample_app.gbx>")

  set(GBX_ESP32S3_APP_BINS "")
  function(gbx_register_standalone_app target_name app_dir)
    file(GLOB _app_srcs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Applications/${app_dir}/src/*.cpp")
    gbx_add_world1_app("${target_name}"
      MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/Applications/${app_dir}/manifest.json"
      SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/Applications/World1Entry/GbxWorld1AppEntry.cpp"
        ${_app_srcs}
        $<TARGET_OBJECTS:GbxWorld1Support>
      INCLUDE_DIRS
        ${_gbx_world1_inc_dirs}
        "${CMAKE_CURRENT_SOURCE_DIR}/Applications/${app_dir}/include"
      LIBS ${ARGN} gcc
    )
    set(_package "${CMAKE_CURRENT_BINARY_DIR}/${target_name}.gbx")
    set(_manifest "${CMAKE_CURRENT_SOURCE_DIR}/Applications/${app_dir}/manifest.json")
    set(_packer "${CMAKE_CURRENT_SOURCE_DIR}/tools/PackGbx.py")
    add_custom_command(OUTPUT "${_package}"
      COMMAND "${CMAKE_OBJCOPY}" --strip-debug "$<TARGET_FILE:${target_name}.gbx.elf>" "${_package}.stripped"
      COMMAND "${Python3_EXECUTABLE}" "${_packer}" "${_package}.stripped" "${_manifest}" "${_package}"
      DEPENDS "${target_name}.gbx.elf" "${_packer}" "${_manifest}"
      BYPRODUCTS "${_package}.stripped" VERBATIM)
    list(APPEND GBX_ESP32S3_APP_BINS "${_package}")
    set(GBX_ESP32S3_APP_BINS "${GBX_ESP32S3_APP_BINS}" PARENT_SCOPE)
  endfunction()

  gbx_register_standalone_app(gbx_app_ai_assistant AiAssistant)
  gbx_register_standalone_app(gbx_app_book_reader BookReader)
  gbx_register_standalone_app(gbx_app_emulators Emulators)
  gbx_register_standalone_app(gbx_app_file_manager FileManager)
  gbx_register_standalone_app(gbx_app_launcher Launcher)
  gbx_register_standalone_app(gbx_app_mail_client MailClient)
  gbx_register_standalone_app(gbx_app_media_player MediaPlayer)
  gbx_register_standalone_app(gbx_app_mesh_communicator MeshCommunicator
    $<TARGET_OBJECTS:GbxWorld1MeshRadio>
    $<TARGET_OBJECTS:GbxWorld1SecurityStorage>)
  gbx_register_standalone_app(gbx_app_native_games NativeGames)
  gbx_register_standalone_app(gbx_app_offline_maps OfflineMaps)
  gbx_register_standalone_app(gbx_app_pocket_pim PocketPim)
  gbx_register_standalone_app(gbx_app_profiles Profiles)
  gbx_register_standalone_app(gbx_app_roguelike Roguelike)
  gbx_register_standalone_app(gbx_app_rss_reader RssReader)
  gbx_register_standalone_app(gbx_app_security_vault SecurityVault
    $<TARGET_OBJECTS:GbxWorld1SecurityStorage>)
  gbx_register_standalone_app(gbx_app_shell Shell)
  gbx_register_standalone_app(gbx_app_telegram_communicator TelegramCommunicator)
  gbx_register_standalone_app(gbx_app_terminal Terminal)

  add_custom_target(gbx_esp32s3_apps ALL DEPENDS ${GBX_ESP32S3_APP_BINS})

  add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/gbx_boot_meta.bin"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/tools/make_boot_meta.py"
      --mode recovery --output "${CMAKE_CURRENT_BINARY_DIR}/gbx_boot_meta.bin"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Bootloader/tools/make_boot_meta.py"
    VERBATIM
  )
  list(APPEND GBX_ESP32S3_BINS "${CMAKE_CURRENT_BINARY_DIR}/gbx_boot_meta.bin")

  add_custom_target(gbx_esp32s3_images ALL DEPENDS ${GBX_ESP32S3_BINS} gbx_esp32s3_apps)
endif()
