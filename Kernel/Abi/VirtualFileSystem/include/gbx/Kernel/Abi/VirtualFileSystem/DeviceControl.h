#pragma once

#include <stdint.h>

#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/Status.h"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

// 32-bit structured typed DeviceControl (ioctl) command word:
//   bits [31:30] = transfer direction (None, Read from device, Write to device, ReadWrite)
//   bits [29:16] = argument byte size (0..16383; validated by World1 -> World0 Call Gate!)
//   bits [15:8]  = device domain (GbxDeviceControlDomain)
//   bits [7:0]   = domain-local command code
typedef uint32_t GbxIoctlCommand;

typedef enum GbxIoctlDirection : uint8_t {
  GBX_IOCTL_DIR_NONE = 0,
  GBX_IOCTL_DIR_READ = 1,
  GBX_IOCTL_DIR_WRITE = 2,
  GBX_IOCTL_DIR_READ_WRITE = 3,
} GbxIoctlDirection;

#define GBX_IOCTL_MAX_PAYLOAD_BYTES 0x3FFFU

#define GBX_IOCTL_MAKE(domain, code, dir, size)                                     \
  ((GbxIoctlCommand)((((uint32_t)(dir) & 0x3U) << 30U) |                            \
                     (((uint32_t)(size) & GBX_IOCTL_MAX_PAYLOAD_BYTES) << 16U) |    \
                     (((uint32_t)(domain) & 0xFFU) << 8U) |                         \
                     ((uint32_t)(code) & 0xFFU)))

#define GBX_IOCTL_GET_DIRECTION(cmd) ((GbxIoctlDirection)(((uint32_t)(cmd) >> 30U) & 0x3U))
#define GBX_IOCTL_GET_SIZE(cmd) ((uint32_t)(((uint32_t)(cmd) >> 16U) & GBX_IOCTL_MAX_PAYLOAD_BYTES))
#define GBX_IOCTL_GET_DOMAIN(cmd) ((uint8_t)(((uint32_t)(cmd) >> 8U) & 0xFFU))
#define GBX_IOCTL_GET_CODE(cmd) ((uint8_t)((uint32_t)(cmd) & 0xFFU))

#define GBX_IOCTL_NO_DATA(domain, code) GBX_IOCTL_MAKE((domain), (code), GBX_IOCTL_DIR_NONE, 0U)
#define GBX_IOCTL_READ_TYPE(domain, code, payload_type) \
  GBX_IOCTL_MAKE((domain), (code), GBX_IOCTL_DIR_READ, sizeof(payload_type))
#define GBX_IOCTL_WRITE_TYPE(domain, code, payload_type) \
  GBX_IOCTL_MAKE((domain), (code), GBX_IOCTL_DIR_WRITE, sizeof(payload_type))
#define GBX_IOCTL_READ_WRITE_TYPE(domain, code, payload_type) \
  GBX_IOCTL_MAKE((domain), (code), GBX_IOCTL_DIR_READ_WRITE, sizeof(payload_type))

typedef enum GbxDeviceControlDomain : uint8_t {
  GBX_IOCTL_DOMAIN_GENERIC = 0x00,
  GBX_IOCTL_DOMAIN_DISPLAY = 0x01,        // /dev/display0    (ST7789 320x240 RGB565 / SDL2)
  GBX_IOCTL_DOMAIN_LORA = 0x02,           // /dev/lora0       (Semtech SX1262 / virtual pipe)
  GBX_IOCTL_DOMAIN_GNSS = 0x03,           // /dev/gnss0       (u-blox GPS receiver)
  GBX_IOCTL_DOMAIN_AUDIO_OUT = 0x04,      // /dev/audio_out0  (I2S speaker DAC)
  GBX_IOCTL_DOMAIN_AUDIO_IN = 0x05,       // /dev/audio_in0   (I2S / PDM microphone)
  GBX_IOCTL_DOMAIN_KEYBOARD = 0x06,       // /dev/keyboard0   (35-key I2C physical QWERTY)
  GBX_IOCTL_DOMAIN_TRACKBALL = 0x07,      // /dev/trackball0  (4-way optical trackball + click)
  GBX_IOCTL_DOMAIN_TOUCH = 0x08,          // /dev/touch0      (GT911 capacitive touch panel)
  GBX_IOCTL_DOMAIN_SERIAL = 0x09,         // /dev/serial0     (external expansion UART)
  GBX_IOCTL_DOMAIN_BATTERY = 0x0A,        // /dev/battery0    (LiPo fuel gauge & charger)
  GBX_IOCTL_DOMAIN_USB = 0x0B,            // /dev/usb0        (USB-C MSC / CDC / JTAG controller)
  GBX_IOCTL_DOMAIN_BLOCK_STORAGE = 0x0C,  // /dev/sd0         (SPI microSD removable block storage)
} GbxDeviceControlDomain;

// ============================================================================
// 0. Generic Device Introspection (supported by all /dev/* nodes)
// ============================================================================

typedef struct GbxGenericDeviceIdentity {
  uint32_t struct_size;
  GbxDeviceControlDomain domain;
  uint8_t instance_index;
  uint16_t driver_version;
  uint32_t capabilities_flags;
  char device_name[32];  // e.g. "display0", "lora0", "sd0"
  char driver_name[32];  // e.g. "Ips28_320x240_St7789", "Sx1262TcxoRfModule"
} GbxGenericDeviceIdentity;

#define GBX_IOCTL_GENERIC_GET_IDENTITY \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_GENERIC, 0x01U, GbxGenericDeviceIdentity)

// ============================================================================
// 1. /dev/display0 — 320x240 RGB565 Display & Backlight
// ============================================================================

typedef enum GbxDisplayPixelEncoding : uint8_t {
  GBX_DISPLAY_PIXEL_RGB565_LE = 0,
  GBX_DISPLAY_PIXEL_RGB565_BE_SPI = 1,
  GBX_DISPLAY_PIXEL_MONO_1BIT = 2,
} GbxDisplayPixelEncoding;

typedef enum GbxDisplayRotation : uint8_t {
  GBX_DISPLAY_ROTATION_LANDSCAPE_0 = 0,
  GBX_DISPLAY_ROTATION_PORTRAIT_90 = 1,
  GBX_DISPLAY_ROTATION_LANDSCAPE_180 = 2,
  GBX_DISPLAY_ROTATION_PORTRAIT_270 = 3,
} GbxDisplayRotation;

typedef struct GbxDisplayDeviceInfo {
  uint32_t struct_size;
  uint16_t width_pixels;   // 320 on LilyGO T-Deck Plus
  uint16_t height_pixels;  // 240 on LilyGO T-Deck Plus
  GbxDisplayPixelEncoding pixel_encoding;
  GbxDisplayRotation current_rotation;
  uint8_t supports_partial_flush;
  uint8_t supports_variable_backlight;
  uint32_t framebuffer_stride_bytes;
  uint32_t framebuffer_total_bytes;
} GbxDisplayDeviceInfo;

typedef struct GbxDisplayPresentRegionRequest {
  uint32_t struct_size;
  GbxHandle pixel_vmo_handle;  // Zero-copy PSRAM VirtualMemoryObject holding RGB565 pixels
  uint32_t vmo_offset_bytes;
  uint32_t row_stride_bytes;
  uint16_t x;
  uint16_t y;
  uint16_t width;
  uint16_t height;
  uint32_t flags;  // Bit 0: wait for DMA completion before returning
} GbxDisplayPresentRegionRequest;

typedef struct GbxDisplayBacklightControl {
  uint32_t struct_size;
  uint16_t brightness_permille;  // 0..1000
  uint8_t blanked;               // 1 = panel sleep / blanked
  uint8_t reserved;
} GbxDisplayBacklightControl;

#define GBX_IOCTL_DISPLAY_GET_INFO \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_DISPLAY, 0x01U, GbxDisplayDeviceInfo)
#define GBX_IOCTL_DISPLAY_PRESENT_REGION \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_DISPLAY, 0x02U, GbxDisplayPresentRegionRequest)
#define GBX_IOCTL_DISPLAY_GET_BACKLIGHT \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_DISPLAY, 0x03U, GbxDisplayBacklightControl)
#define GBX_IOCTL_DISPLAY_SET_BACKLIGHT \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_DISPLAY, 0x04U, GbxDisplayBacklightControl)
#define GBX_IOCTL_DISPLAY_SET_ROTATION \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_DISPLAY, 0x05U, uint32_t)

// ============================================================================
// 2. /dev/lora0 — Sub-GHz LoRa Transceiver Device Control
// ============================================================================

typedef enum GbxLoraRadioOperatingState : uint8_t {
  GBX_LORA_STATE_SLEEP = 0,
  GBX_LORA_STATE_STANDBY = 1,
  GBX_LORA_STATE_RECEIVING = 2,
  GBX_LORA_STATE_RECEIVING_DUTY_CYCLE = 3,
  GBX_LORA_STATE_TRANSMITTING = 4,
} GbxLoraRadioOperatingState;

typedef struct GbxLoraModulationConfig {
  uint32_t struct_size;
  uint32_t frequency_hz;
  uint32_t bandwidth_hz;
  uint8_t spreading_factor;         // SF5..SF12
  uint8_t coding_rate_denominator;  // 5 (4/5) .. 8 (4/8)
  uint16_t sync_word;               // Physical LoRa frame sync word
  uint16_t preamble_symbols;
  int8_t tx_power_dbm;
  uint8_t crc_enabled;
  uint8_t invert_iq;
  uint8_t low_data_rate_optimize;
  uint16_t reserved;
} GbxLoraModulationConfig;

typedef struct GbxLoraReceiveModeRequest {
  uint32_t struct_size;
  uint8_t low_power_duty_cycle;
  uint8_t wake_on_dio1_interrupt;
  uint16_t reserved;
  uint32_t rx_window_microseconds;
  uint32_t sleep_window_microseconds;
} GbxLoraReceiveModeRequest;

typedef struct GbxLoraRadioStatus {
  uint32_t struct_size;
  GbxLoraRadioOperatingState operating_state;
  int8_t last_packet_snr_quarter_db;
  int16_t instantaneous_rssi_dbm;
  int16_t last_packet_rssi_dbm;
  uint16_t reserved;
  uint32_t rx_packet_count;
  uint32_t tx_packet_count;
  uint32_t crc_error_count;
} GbxLoraRadioStatus;

#define GBX_IOCTL_LORA_ENTER_STANDBY GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_LORA, 0x01U)
#define GBX_IOCTL_LORA_SET_MODULATION \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_LORA, 0x02U, GbxLoraModulationConfig)
#define GBX_IOCTL_LORA_GET_MODULATION \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_LORA, 0x03U, GbxLoraModulationConfig)
#define GBX_IOCTL_LORA_START_RECEIVE \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_LORA, 0x04U, GbxLoraReceiveModeRequest)
#define GBX_IOCTL_LORA_GET_STATUS \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_LORA, 0x05U, GbxLoraRadioStatus)

// ============================================================================
// 3. /dev/gnss0 — GNSS Receiver Device Control
// ============================================================================

typedef enum GbxGnssPowerMode : uint8_t {
  GBX_GNSS_POWER_BACKUP_OFF = 0,       // Zero RF draw in backup standby
  GBX_GNSS_POWER_CONTINUOUS_NAV = 1,   // Full 1..5 Hz tracking
  GBX_GNSS_POWER_ECO_CYCLIC = 2,       // Cyclic low-power tracking
} GbxGnssPowerMode;

typedef struct GbxGnssFixSnapshot {
  uint32_t struct_size;
  int32_t latitude_e7;
  int32_t longitude_e7;
  int32_t altitude_mm;
  uint32_t ground_speed_mm_per_s;
  uint16_t heading_decidegrees;
  uint16_t hdop_hundredths;
  uint8_t satellites_used;
  uint8_t fix_valid;
  uint16_t reserved;
  int64_t utc_unix_seconds;
} GbxGnssFixSnapshot;

typedef struct GbxGnssControlRequest {
  uint32_t struct_size;
  GbxGnssPowerMode power_mode;
  uint8_t enable_pps_time_sync;
  uint16_t update_interval_ms;
} GbxGnssControlRequest;

#define GBX_IOCTL_GNSS_GET_LATEST_FIX \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_GNSS, 0x01U, GbxGnssFixSnapshot)
#define GBX_IOCTL_GNSS_SET_CONTROL \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_GNSS, 0x02U, GbxGnssControlRequest)
#define GBX_IOCTL_GNSS_GET_CONTROL \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_GNSS, 0x03U, GbxGnssControlRequest)
#define GBX_IOCTL_GNSS_COLD_START GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_GNSS, 0x04U)

// ============================================================================
// 4. /dev/audio_out0 & 5. /dev/audio_in0 — I2S Speaker & Microphone
// ============================================================================

typedef struct GbxAudioStreamConfig {
  uint32_t struct_size;
  uint32_t sample_rate_hz;  // e.g. 16000, 22050, 44100, 48000
  uint8_t channels;         // 1 = mono, 2 = stereo
  uint8_t bits_per_sample;  // 16
  uint16_t dma_period_frames;
} GbxAudioStreamConfig;

typedef struct GbxAudioVolumeControl {
  uint32_t struct_size;
  uint16_t volume_permille;  // 0..1000
  uint8_t muted;
  uint8_t reserved;
} GbxAudioVolumeControl;

typedef struct GbxAudioCaptureGainControl {
  uint32_t struct_size;
  int16_t gain_tenth_db;
  uint8_t automatic_gain_control;
  uint8_t high_pass_filter;
} GbxAudioCaptureGainControl;

#define GBX_IOCTL_AUDIO_OUT_CONFIGURE \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_AUDIO_OUT, 0x01U, GbxAudioStreamConfig)
#define GBX_IOCTL_AUDIO_OUT_GET_VOLUME \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_AUDIO_OUT, 0x02U, GbxAudioVolumeControl)
#define GBX_IOCTL_AUDIO_OUT_SET_VOLUME \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_AUDIO_OUT, 0x03U, GbxAudioVolumeControl)
#define GBX_IOCTL_AUDIO_OUT_DRAIN GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_AUDIO_OUT, 0x04U)
#define GBX_IOCTL_AUDIO_OUT_DROP GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_AUDIO_OUT, 0x05U)

#define GBX_IOCTL_AUDIO_IN_CONFIGURE \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_AUDIO_IN, 0x01U, GbxAudioStreamConfig)
#define GBX_IOCTL_AUDIO_IN_SET_GAIN \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_AUDIO_IN, 0x02U, GbxAudioCaptureGainControl)
#define GBX_IOCTL_AUDIO_IN_GET_GAIN \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_AUDIO_IN, 0x03U, GbxAudioCaptureGainControl)
#define GBX_IOCTL_AUDIO_IN_START GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_AUDIO_IN, 0x04U)
#define GBX_IOCTL_AUDIO_IN_STOP GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_AUDIO_IN, 0x05U)

// ============================================================================
// 6. /dev/keyboard0 — 35-Key Physical QWERTY (EN / RU Phonetic / RU ЙЦУКЕН)
// ============================================================================

typedef enum GbxKeyboardLayoutMode : uint8_t {
  GBX_KEYBOARD_LAYOUT_EN_QWERTY = 0,
  GBX_KEYBOARD_LAYOUT_RU_PHONETIC = 1,
  GBX_KEYBOARD_LAYOUT_RU_JCUKEN = 2,
} GbxKeyboardLayoutMode;

typedef struct GbxKeyboardDeviceConfig {
  uint32_t struct_size;
  uint16_t backlight_permille;  // 0..1000
  uint16_t repeat_delay_ms;
  uint16_t repeat_interval_ms;
  GbxKeyboardLayoutMode active_layout;
  uint8_t wake_from_light_sleep;
} GbxKeyboardDeviceConfig;

#define GBX_IOCTL_KEYBOARD_GET_CONFIG \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_KEYBOARD, 0x01U, GbxKeyboardDeviceConfig)
#define GBX_IOCTL_KEYBOARD_SET_CONFIG \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_KEYBOARD, 0x02U, GbxKeyboardDeviceConfig)
#define GBX_IOCTL_KEYBOARD_FLUSH_EVENTS GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_KEYBOARD, 0x03U)

// ============================================================================
// 7. /dev/trackball0 — 4-Direction Optical Trackball + Click
// ============================================================================

typedef struct GbxTrackballDeviceConfig {
  uint32_t struct_size;
  uint16_t sensitivity_percent;  // 100 = 1:1
  uint8_t acceleration_enabled;
  uint8_t wake_from_light_sleep;
} GbxTrackballDeviceConfig;

typedef struct GbxTrackballDeltaSample {
  int16_t delta_x;
  int16_t delta_y;
  uint8_t button_pressed;
  uint8_t reserved[3];
  GbxMonotonicNanoseconds timestamp_ns;
} GbxTrackballDeltaSample;

#define GBX_IOCTL_TRACKBALL_GET_CONFIG \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_TRACKBALL, 0x01U, GbxTrackballDeviceConfig)
#define GBX_IOCTL_TRACKBALL_SET_CONFIG \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_TRACKBALL, 0x02U, GbxTrackballDeviceConfig)
#define GBX_IOCTL_TRACKBALL_READ_DELTA \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_TRACKBALL, 0x03U, GbxTrackballDeltaSample)

// ============================================================================
// 8. /dev/touch0 — GT911 Capacitive Touch Panel (320x240)
// ============================================================================

#define GBX_TOUCH_MAX_POINTS 5U

typedef struct GbxTouchPanelConfig {
  uint32_t struct_size;
  uint16_t width_pixels;
  uint16_t height_pixels;
  uint8_t max_points;
  uint8_t enabled;
  uint16_t active_poll_hz;
} GbxTouchPanelConfig;

typedef struct GbxTouchPoint {
  uint16_t x;
  uint16_t y;
  uint8_t pointer_id;
  uint8_t touching;
  uint16_t reserved;
} GbxTouchPoint;

typedef struct GbxTouchFrameSnapshot {
  uint32_t struct_size;
  uint32_t active_point_count;
  GbxMonotonicNanoseconds timestamp_ns;
  GbxTouchPoint points[GBX_TOUCH_MAX_POINTS];
} GbxTouchFrameSnapshot;

#define GBX_IOCTL_TOUCH_GET_CONFIG \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_TOUCH, 0x01U, GbxTouchPanelConfig)
#define GBX_IOCTL_TOUCH_SET_CONFIG \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_TOUCH, 0x02U, GbxTouchPanelConfig)
#define GBX_IOCTL_TOUCH_READ_SNAPSHOT \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_TOUCH, 0x03U, GbxTouchFrameSnapshot)

// ============================================================================
// 9. /dev/serial0 — External UART Serial Monitor & Hardware Debug Port
// ============================================================================

typedef enum GbxSerialParity : uint8_t {
  GBX_SERIAL_PARITY_NONE = 0,
  GBX_SERIAL_PARITY_EVEN = 1,
  GBX_SERIAL_PARITY_ODD = 2,
} GbxSerialParity;

typedef struct GbxSerialLineConfig {
  uint32_t struct_size;
  uint32_t baud_rate;
  uint8_t data_bits;  // 7 or 8
  uint8_t stop_bits;  // 1 or 2
  GbxSerialParity parity;
  uint8_t hardware_rts_cts;
  uint32_t rx_timeout_ms;
} GbxSerialLineConfig;

typedef struct GbxSerialQueueStatus {
  uint32_t struct_size;
  uint32_t rx_available_bytes;
  uint32_t tx_pending_bytes;
  uint32_t framing_error_count;
  uint32_t fifo_overrun_count;
} GbxSerialQueueStatus;

#define GBX_IOCTL_SERIAL_GET_LINE_CONFIG \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_SERIAL, 0x01U, GbxSerialLineConfig)
#define GBX_IOCTL_SERIAL_SET_LINE_CONFIG \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_SERIAL, 0x02U, GbxSerialLineConfig)
#define GBX_IOCTL_SERIAL_GET_QUEUE_STATUS \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_SERIAL, 0x03U, GbxSerialQueueStatus)
#define GBX_IOCTL_SERIAL_PURGE_FIFOS GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_SERIAL, 0x04U)
#define GBX_IOCTL_SERIAL_SEND_BREAK \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_SERIAL, 0x05U, uint32_t)

// ============================================================================
// 10. /dev/battery0 — LiPo ~2000 mAh Telemetry & Low-Voltage Alerts
// ============================================================================

typedef struct GbxBatteryTelemetry {
  uint32_t struct_size;
  uint16_t voltage_mv;
  int16_t current_ma;
  uint8_t state_of_charge_percent;
  uint8_t external_usb_power_present;
  uint8_t charging_active;
  uint8_t low_battery_warning;
  int16_t temperature_deci_celsius;
  uint16_t estimated_minutes_remaining;
} GbxBatteryTelemetry;

#define GBX_IOCTL_BATTERY_READ_TELEMETRY \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_BATTERY, 0x01U, GbxBatteryTelemetry)
#define GBX_IOCTL_BATTERY_SET_WARNING_MV \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_BATTERY, 0x02U, uint32_t)

// ============================================================================
// 11. /dev/usb0 — USB-C Controller (Charging / Mass Storage SD / CDC Console)
// ============================================================================

typedef enum GbxUsbMode : uint8_t {
  GBX_USB_MODE_CHARGING_ONLY = 0,
  GBX_USB_MODE_MASS_STORAGE_SD = 1,  // Unmounts /sd from VFS first to prevent FAT corruption!
  GBX_USB_MODE_SERIAL_CONSOLE = 2,
  GBX_USB_MODE_COMPOSITE_CDC_JTAG = 3,
} GbxUsbMode;

typedef struct GbxUsbControllerStatus {
  uint32_t struct_size;
  GbxUsbMode active_mode;
  uint8_t vbus_present;
  uint8_t host_configured;
  uint8_t sd_exclusively_exported_to_host;
  uint64_t bytes_read_by_host;
  uint64_t bytes_written_by_host;
} GbxUsbControllerStatus;

#define GBX_IOCTL_USB_GET_STATUS \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_USB, 0x01U, GbxUsbControllerStatus)
#define GBX_IOCTL_USB_SET_MODE \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_USB, 0x02U, uint32_t)
#define GBX_IOCTL_USB_DETACH_MASS_STORAGE GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_USB, 0x03U)

// ============================================================================
// 12. /dev/sd0 — SPI microSD Block Storage & BlockBufferCache Telemetry
// ============================================================================

typedef struct GbxBlockStorageInfo {
  uint32_t struct_size;
  uint32_t block_size_bytes;
  uint64_t total_blocks;
  GbxMediaGeneration media_generation;
  uint8_t media_present;
  uint8_t read_only;
  uint8_t removable_media;
  uint8_t reserved;
  uint32_t spi_bus_clock_hz;
  uint32_t reserved2;
} GbxBlockStorageInfo;

typedef struct GbxBlockDiscardRange {
  uint64_t first_block;
  uint64_t block_count;
} GbxBlockDiscardRange;

typedef struct GbxBlockBufferCacheTelemetry {
  uint32_t struct_size;
  GbxMediaGeneration active_media_generation;
  uint32_t total_cache_slots;
  uint32_t resident_clean_slots;
  uint32_t resident_dirty_slots;
  uint64_t cache_hits;
  uint64_t cache_misses;
  uint64_t read_ahead_prefetches;
  uint64_t dirty_writebacks;
  uint64_t fenced_stale_generation_drops;
} GbxBlockBufferCacheTelemetry;

#define GBX_IOCTL_BLOCK_GET_INFO \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_BLOCK_STORAGE, 0x01U, GbxBlockStorageInfo)
#define GBX_IOCTL_BLOCK_FLUSH_BARRIER GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_BLOCK_STORAGE, 0x02U)
#define GBX_IOCTL_BLOCK_DISCARD_RANGE \
  GBX_IOCTL_WRITE_TYPE(GBX_IOCTL_DOMAIN_BLOCK_STORAGE, 0x03U, GbxBlockDiscardRange)
#define GBX_IOCTL_BLOCK_PREPARE_SAFE_EJECT GBX_IOCTL_NO_DATA(GBX_IOCTL_DOMAIN_BLOCK_STORAGE, 0x04U)
#define GBX_IOCTL_BLOCK_GET_CACHE_TELEMETRY \
  GBX_IOCTL_READ_TYPE(GBX_IOCTL_DOMAIN_BLOCK_STORAGE, 0x05U, GbxBlockBufferCacheTelemetry)

#ifdef __cplusplus
}  // extern "C"

#include <type_traits>

static_assert(GBX_IOCTL_GET_DOMAIN(GBX_IOCTL_DISPLAY_GET_INFO) == GBX_IOCTL_DOMAIN_DISPLAY);
static_assert(GBX_IOCTL_GET_DIRECTION(GBX_IOCTL_DISPLAY_GET_INFO) == GBX_IOCTL_DIR_READ);
static_assert(GBX_IOCTL_GET_SIZE(GBX_IOCTL_DISPLAY_GET_INFO) == sizeof(GbxDisplayDeviceInfo));

static_assert(std::is_trivially_copyable_v<GbxGenericDeviceIdentity>);
static_assert(std::is_trivially_copyable_v<GbxDisplayDeviceInfo>);
static_assert(std::is_trivially_copyable_v<GbxDisplayPresentRegionRequest>);
static_assert(std::is_trivially_copyable_v<GbxDisplayBacklightControl>);
static_assert(std::is_trivially_copyable_v<GbxLoraModulationConfig>);
static_assert(std::is_trivially_copyable_v<GbxLoraReceiveModeRequest>);
static_assert(std::is_trivially_copyable_v<GbxLoraRadioStatus>);
static_assert(std::is_trivially_copyable_v<GbxGnssFixSnapshot>);
static_assert(std::is_trivially_copyable_v<GbxGnssControlRequest>);
static_assert(std::is_trivially_copyable_v<GbxAudioStreamConfig>);
static_assert(std::is_trivially_copyable_v<GbxAudioVolumeControl>);
static_assert(std::is_trivially_copyable_v<GbxAudioCaptureGainControl>);
static_assert(std::is_trivially_copyable_v<GbxKeyboardDeviceConfig>);
static_assert(std::is_trivially_copyable_v<GbxTrackballDeviceConfig>);
static_assert(std::is_trivially_copyable_v<GbxTrackballDeltaSample>);
static_assert(std::is_trivially_copyable_v<GbxTouchPanelConfig>);
static_assert(std::is_trivially_copyable_v<GbxTouchPoint>);
static_assert(std::is_trivially_copyable_v<GbxTouchFrameSnapshot>);
static_assert(std::is_trivially_copyable_v<GbxSerialLineConfig>);
static_assert(std::is_trivially_copyable_v<GbxSerialQueueStatus>);
static_assert(std::is_trivially_copyable_v<GbxBatteryTelemetry>);
static_assert(std::is_trivially_copyable_v<GbxUsbControllerStatus>);
static_assert(std::is_trivially_copyable_v<GbxBlockStorageInfo>);
static_assert(std::is_trivially_copyable_v<GbxBlockDiscardRange>);
static_assert(std::is_trivially_copyable_v<GbxBlockBufferCacheTelemetry>);
#endif
