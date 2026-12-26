/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMedia
 * File:   AudioCodecKind.hpp
 *
 * Layer 2 audio streaming, codecs, playback, and alert-tone API header for audio codec kind.
 * Primary types: AudioCodecKind, AudioContainerKind, AudioContainerProbe, AudioFormatSniffer.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Media/AudioSampleFormat.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Optional.hpp"

namespace gbx::api::media {

enum class AudioCodecKind : std::uint8_t {
  Unknown = 0,
  PcmWav = 1,
  Mp3 = 2,
  OpusVoice = 3,
  ImaAdpcm = 4,
};

enum class AudioContainerKind : std::uint8_t {
  Unknown = 0,
  RiffWave = 1,
  MpegAudioStream = 2,
  OggPageStream = 3,
};

struct AudioContainerProbe {
  AudioCodecKind codec{AudioCodecKind::Unknown};
  AudioContainerKind container{AudioContainerKind::Unknown};
  std::uint32_t audio_stream_offset_bytes{0U};
  bool has_id3v2_tag{false};
  foundation::Optional<AudioSampleFormat> detected_pcm_format{foundation::kNullOpt};

  [[nodiscard]] constexpr bool is_recognized() const noexcept {
    return codec != AudioCodecKind::Unknown;
  }
};

// Stateless deterministic magic-byte container sniffer and extension classifier for SD media files.
class AudioFormatSniffer {
 public:
  AudioFormatSniffer() = delete;

  [[nodiscard]] static constexpr std::string_view codec_name(AudioCodecKind codec) noexcept {
    switch (codec) {
      case AudioCodecKind::Unknown:
        return "Unknown";
      case AudioCodecKind::PcmWav:
        return "PCM WAV";
      case AudioCodecKind::Mp3:
        return "MPEG-1/2 Layer III (MP3)";
      case AudioCodecKind::OpusVoice:
        return "Ogg Opus Voice";
      case AudioCodecKind::ImaAdpcm:
        return "IMA ADPCM WAV";
    }
    return "Unknown";
  }

  [[nodiscard]] static constexpr std::string_view canonical_extension(
      AudioCodecKind codec) noexcept {
    switch (codec) {
      case AudioCodecKind::Unknown:
        return "";
      case AudioCodecKind::PcmWav:
        return ".wav";
      case AudioCodecKind::Mp3:
        return ".mp3";
      case AudioCodecKind::OpusVoice:
        return ".opus";
      case AudioCodecKind::ImaAdpcm:
        return ".wav";
    }
    return "";
  }

  [[nodiscard]] static constexpr std::string_view canonical_mime_type(
      AudioCodecKind codec) noexcept {
    switch (codec) {
      case AudioCodecKind::Unknown:
        return "application/octet-stream";
      case AudioCodecKind::PcmWav:
      case AudioCodecKind::ImaAdpcm:
        return "audio/wav";
      case AudioCodecKind::Mp3:
        return "audio/mpeg";
      case AudioCodecKind::OpusVoice:
        return "audio/ogg; codecs=opus";
    }
    return "application/octet-stream";
  }

  [[nodiscard]] static constexpr AudioCodecKind classify_extension(
      std::string_view path_or_extension) noexcept {
    const std::size_t dot_pos = path_or_extension.rfind('.');
    const std::string_view ext = (dot_pos == std::string_view::npos)
                                     ? path_or_extension
                                     : path_or_extension.substr(dot_pos);
    if (equals_ascii_icase(ext, ".wav") || equals_ascii_icase(ext, "wav")) {
      return AudioCodecKind::PcmWav;
    }
    if (equals_ascii_icase(ext, ".mp3") || equals_ascii_icase(ext, "mp3")) {
      return AudioCodecKind::Mp3;
    }
    if (equals_ascii_icase(ext, ".opus") || equals_ascii_icase(ext, "opus") ||
        equals_ascii_icase(ext, ".ogg") || equals_ascii_icase(ext, "ogg")) {
      return AudioCodecKind::OpusVoice;
    }
    if (equals_ascii_icase(ext, ".adpcm") || equals_ascii_icase(ext, "adpcm") ||
        equals_ascii_icase(ext, ".ima") || equals_ascii_icase(ext, "ima")) {
      return AudioCodecKind::ImaAdpcm;
    }
    return AudioCodecKind::Unknown;
  }

  // Sniffs audio codec and container structure from the leading bytes of a stream (typically 64..512 B).
  [[nodiscard]] static constexpr AudioContainerProbe sniff_magic_bytes(
      std::span<const std::uint8_t> header_bytes) noexcept {
    if (header_bytes.size() < 4U) {
      return AudioContainerProbe{};
    }

    // 1. RIFF/WAVE container ("RIFF" <size:u32le> "WAVE")
    if (header_bytes.size() >= 12U && matches_fourcc(header_bytes, 0U, 'R', 'I', 'F', 'F') &&
        matches_fourcc(header_bytes, 8U, 'W', 'A', 'V', 'E')) {
      return probe_riff_wave(header_bytes);
    }

    // 2. Ogg bitstream ("OggS") carrying an "OpusHead" identification header packet
    if (header_bytes.size() >= 28U && matches_fourcc(header_bytes, 0U, 'O', 'g', 'g', 'S')) {
      const std::uint8_t page_segments = header_bytes[26];
      const std::size_t packet_offset = 27U + static_cast<std::size_t>(page_segments);
      if (packet_offset + 8U <= header_bytes.size() &&
          matches_fourcc(header_bytes, packet_offset, 'O', 'p', 'u', 's') &&
          matches_fourcc(header_bytes, packet_offset + 4U, 'H', 'e', 'a', 'd')) {
        AudioContainerProbe result{};
        result.codec = AudioCodecKind::OpusVoice;
        result.container = AudioContainerKind::OggPageStream;
        result.audio_stream_offset_bytes = 0U;
        return result;
      }
    }

    // 3. ID3v2-prefixed MPEG Layer III stream ("ID3" ver rev flags <28-bit synchsafe size>)
    if (header_bytes.size() >= 10U && header_bytes[0] == 'I' && header_bytes[1] == 'D' &&
        header_bytes[2] == '3' && header_bytes[3] < 0xFFU && header_bytes[4] < 0xFFU &&
        ((header_bytes[6] | header_bytes[7] | header_bytes[8] | header_bytes[9]) & 0x80U) == 0U) {
      const std::uint32_t tag_payload_bytes =
          (static_cast<std::uint32_t>(header_bytes[6]) << 21U) |
          (static_cast<std::uint32_t>(header_bytes[7]) << 14U) |
          (static_cast<std::uint32_t>(header_bytes[8]) << 7U) |
          static_cast<std::uint32_t>(header_bytes[9]);
      const std::uint32_t footer_bytes = ((header_bytes[5] & 0x10U) != 0U) ? 10U : 0U;
      const std::uint32_t frame_start = 10U + tag_payload_bytes + footer_bytes;

      AudioContainerProbe result{};
      result.codec = AudioCodecKind::Mp3;
      result.container = AudioContainerKind::MpegAudioStream;
      result.audio_stream_offset_bytes = frame_start;
      result.has_id3v2_tag = true;
      if (static_cast<std::size_t>(frame_start) + 4U <= header_bytes.size() &&
          !is_valid_mp3_frame_sync(header_bytes.subspan(frame_start, 4U))) {
        result.codec = AudioCodecKind::Unknown;
        result.container = AudioContainerKind::Unknown;
      }
      return result;
    }

    // 4. Raw MPEG-1 / MPEG-2 / MPEG-2.5 Layer III frame sync
    if (is_valid_mp3_frame_sync(header_bytes.subspan(0U, 4U))) {
      AudioContainerProbe result{};
      result.codec = AudioCodecKind::Mp3;
      result.container = AudioContainerKind::MpegAudioStream;
      result.audio_stream_offset_bytes = 0U;
      return result;
    }

    return AudioContainerProbe{};
  }

  [[nodiscard]] static constexpr bool is_valid_mp3_frame_sync(
      std::span<const std::uint8_t> four_bytes) noexcept {
    if (four_bytes.size() < 4U) {
      return false;
    }
    if (four_bytes[0] != 0xFFU || (four_bytes[1] & 0xE0U) != 0xE0U) {
      return false;
    }
    const std::uint8_t mpeg_version_bits = static_cast<std::uint8_t>((four_bytes[1] >> 3U) & 0x03U);
    const std::uint8_t layer_bits = static_cast<std::uint8_t>((four_bytes[1] >> 1U) & 0x03U);
    const std::uint8_t bitrate_index = static_cast<std::uint8_t>((four_bytes[2] >> 4U) & 0x0FU);
    const std::uint8_t sample_rate_index = static_cast<std::uint8_t>((four_bytes[2] >> 2U) & 0x03U);
    // Version 01 is reserved; Layer III is encoded as 01; bitrate 0xF and sample_rate 0x3 are invalid.
    return mpeg_version_bits != 0x01U && layer_bits == 0x01U && bitrate_index != 0x0FU &&
           bitrate_index != 0x00U && sample_rate_index != 0x03U;
  }

 private:
  [[nodiscard]] static constexpr char to_ascii_lower(char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
  }

  [[nodiscard]] static constexpr bool equals_ascii_icase(std::string_view lhs,
                                                         std::string_view rhs) noexcept {
    if (lhs.size() != rhs.size()) {
      return false;
    }
    for (std::size_t idx = 0U; idx < lhs.size(); ++idx) {
      if (to_ascii_lower(lhs[idx]) != to_ascii_lower(rhs[idx])) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] static constexpr bool matches_fourcc(std::span<const std::uint8_t> buf,
                                                     std::size_t offset, char c0, char c1, char c2,
                                                     char c3) noexcept {
    return offset + 4U <= buf.size() && buf[offset] == static_cast<std::uint8_t>(c0) &&
           buf[offset + 1U] == static_cast<std::uint8_t>(c1) &&
           buf[offset + 2U] == static_cast<std::uint8_t>(c2) &&
           buf[offset + 3U] == static_cast<std::uint8_t>(c3);
  }

  [[nodiscard]] static constexpr AudioContainerProbe probe_riff_wave(
      std::span<const std::uint8_t> buf) noexcept {
    AudioContainerProbe out{};
    out.codec = AudioCodecKind::PcmWav;
    out.container = AudioContainerKind::RiffWave;

    std::size_t cursor = 12U;
    while (cursor + 8U <= buf.size()) {
      const std::uint32_t chunk_size =
          (static_cast<std::uint32_t>(buf[cursor + 4U])) |
          (static_cast<std::uint32_t>(buf[cursor + 5U]) << 8U) |
          (static_cast<std::uint32_t>(buf[cursor + 6U]) << 16U) |
          (static_cast<std::uint32_t>(buf[cursor + 7U]) << 24U);

      if (matches_fourcc(buf, cursor, 'f', 'm', 't', ' ') && chunk_size >= 16U &&
          cursor + 8U + 16U <= buf.size()) {
        const std::size_t fmt_off = cursor + 8U;
        const std::uint16_t format_tag = static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(buf[fmt_off]) |
            (static_cast<std::uint16_t>(buf[fmt_off + 1U]) << 8U));
        const std::uint16_t channels = static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(buf[fmt_off + 2U]) |
            (static_cast<std::uint16_t>(buf[fmt_off + 3U]) << 8U));
        const std::uint32_t rate_hz =
            (static_cast<std::uint32_t>(buf[fmt_off + 4U])) |
            (static_cast<std::uint32_t>(buf[fmt_off + 5U]) << 8U) |
            (static_cast<std::uint32_t>(buf[fmt_off + 6U]) << 16U) |
            (static_cast<std::uint32_t>(buf[fmt_off + 7U]) << 24U);
        const std::uint16_t bits_per_sample = static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(buf[fmt_off + 14U]) |
            (static_cast<std::uint16_t>(buf[fmt_off + 15U]) << 8U));

        if (format_tag == 0x0011U) {
          out.codec = AudioCodecKind::ImaAdpcm;
        } else if (format_tag == 0x0055U) {
          out.codec = AudioCodecKind::Mp3;
        } else if (format_tag == 0x0001U && channels >= 1U && channels <= 2U) {
          out.codec = AudioCodecKind::PcmWav;
          SampleEncoding enc = SampleEncoding::Signed16LittleEndian;
          bool enc_ok = true;
          if (bits_per_sample == 8U) {
            enc = SampleEncoding::Unsigned8;
          } else if (bits_per_sample == 16U) {
            enc = SampleEncoding::Signed16LittleEndian;
          } else if (bits_per_sample == 24U || bits_per_sample == 32U) {
            enc = SampleEncoding::Signed24In32;
          } else {
            enc_ok = false;
          }
          if (enc_ok) {
            const AudioSampleFormat candidate{enc, rate_hz, static_cast<std::uint8_t>(channels)};
            if (candidate.is_valid()) {
              out.detected_pcm_format = candidate;
            }
          }
        }
      } else if (matches_fourcc(buf, cursor, 'd', 'a', 't', 'a')) {
        out.audio_stream_offset_bytes = static_cast<std::uint32_t>(cursor + 8U);
        break;
      }

      const std::size_t padded_chunk =
          static_cast<std::size_t>(chunk_size) + ((chunk_size & 1U) != 0U ? 1U : 0U);
      if (buf.size() - (cursor + 8U) < padded_chunk) {
        break;
      }
      cursor += 8U + padded_chunk;
    }
    return out;
  }
};

inline constexpr std::array<std::uint8_t, 4U> kSampleMp3SyncHeader{0xFFU, 0xFBU, 0x90U, 0x64U};
static_assert(AudioFormatSniffer::sniff_magic_bytes(kSampleMp3SyncHeader).codec ==
              AudioCodecKind::Mp3);
static_assert(AudioFormatSniffer::classify_extension("podcast_episode.OPUS") ==
              AudioCodecKind::OpusVoice);

}  // namespace gbx::api::media
