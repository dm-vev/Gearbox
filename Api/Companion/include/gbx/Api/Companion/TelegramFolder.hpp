#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::companion {

struct TelegramFolderIdTag {};
using TelegramFolderId = foundation::StrongId<TelegramFolderIdTag, std::uint16_t>;

// Telegram dialog filter / folder tab (e.g. "Все чаты", "Личные", "Работа", "Каналы") rendered
// along the top tab strip of the 320x240 communicator Telegram client.
struct TelegramFolder {
  static constexpr std::size_t kMaxTitleBytes = 47U;
  static constexpr TelegramFolderId kAllChatsFolderId{1U};

  TelegramFolderId folder_id{kAllChatsFolderId};
  foundation::StaticString<kMaxTitleBytes> title{};
  std::uint32_t total_dialog_count{0U};
  std::uint32_t unread_dialog_count{0U};
  std::uint32_t unread_unmuted_count{0U};
  bool muted{false};
  bool include_archived{false};

  [[nodiscard]] static TelegramFolder make_all_chats(std::uint32_t unread_dialogs = 0U) noexcept {
    TelegramFolder folder{};
    folder.folder_id = kAllChatsFolderId;
    (void)folder.title.assign("All");
    folder.unread_dialog_count = unread_dialogs;
    folder.unread_unmuted_count = unread_dialogs;
    return folder;
  }

  [[nodiscard]] constexpr bool has_unmuted_badge() const noexcept {
    return !muted && unread_unmuted_count > 0U;
  }

  [[nodiscard]] bool operator==(const TelegramFolder& other) const noexcept {
    return folder_id == other.folder_id && title.view() == other.title.view() &&
           unread_dialog_count == other.unread_dialog_count && muted == other.muted;
  }
};

}  // namespace gbx::api::companion
