// Gearbox6 OS — durable correlation of wire IDs with bounded local model IDs.
#pragma once
#include "TDeckShellBridge.hpp"
#include "gbx/Applications/AiAssistant/AiLiveBinding.hpp"
#include "gbx/Applications/MailClient/MailLiveBinding.hpp"
#include "gbx/Applications/RssReader/RssLiveBinding.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramLiveBinding.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::system_image::bridge
{
namespace tg = apps::telegram_communicator;
namespace mail = apps::mail_client;
namespace rss = apps::rss_reader;
namespace ai = apps::ai_assistant;
using Context = apps::desktop_shell::DesktopShellLiveContext;

struct Mapping
{
    std::uint64_t owner{}, remote{}, local{};
};
template <std::size_t N> struct IdTable
{
    std::array<Mapping, N> rows{};
    std::uint64_t Find(std::uint64_t owner, std::uint64_t remote) const noexcept
    {
        for (const auto& row : rows)
        {
            if (row.owner == owner && row.remote == remote)
            {
                return row.local;
            }
        }
        return 0;
    }
    template <typename Exists> void Put(Mapping value, Exists exists) noexcept
    {
        for (auto& row : rows)
        {
            if (row.local == value.local || !row.local || !exists(row.local))
            {
                row = value;
                return;
            }
        }
    }
};

struct Index
{
    static constexpr Text kPath = "/sd/cache/bridge.ckpt";
    static constexpr std::uint32_t kMagic = 0x31584449;
    std::uint64_t telegramCursor{}, mailCursor{};
    IdTable<tg::TelegramChatController::kMaxMessages> messages{};
    IdTable<mail::MailInboxModel::kMaxMessages> letters{};
    IdTable<rss::RssFeedStore::kMaxFeeds> feeds{};
    IdTable<rss::RssFeedStore::kMaxArticles> articles{};

    std::uint64_t telegramPosition{}, rssPosition{};
    template <typename Visit> void Fields(Visit visit) noexcept
    {
        visit(telegramCursor);
        visit(mailCursor);
        auto table = [&](auto& ids) noexcept
        {
            for (auto& row : ids.rows)
            {
                visit(row.owner);
                visit(row.remote);
                visit(row.local);
            }
        };
        table(messages);
        table(letters);
        table(feeds);
        table(articles);
        visit(telegramPosition);
        visit(rssPosition);
    }

    [[nodiscard]] Status Save(TDeckStorageClock& sc, Buffer scratch) noexcept
    {
        static_assert(sizeof(Index) <= 2048);
        auto payload = scratch.first(2048);
        std::size_t off = 0;
        Fields(
            [&](std::uint64_t x) noexcept
            {
                foundation::write_little_endian_u64(payload.data() + off, x);
                off += 8;
            });
        auto out = scratch.subspan(2048);
        const auto n = foundation::CheckpointEnvelope::Seal(kMagic, 2, payload.first(off), out);
        return n ? detail::WriteVfsFileHelper(sc, kPath, out.first(*n)) : n.error();
    }

    void Load(TDeckStorageClock& sc, Buffer scratch) noexcept
    {
        const auto n = detail::ReadByteFile(sc, kPath, scratch);
        if (!n)
        {
            return;
        }
        auto payload = foundation::CheckpointEnvelope::Verify(kMagic, 2, scratch.first(*n));
        const bool legacy = !payload;
        if (legacy)
            payload = foundation::CheckpointEnvelope::Verify(kMagic, 1, scratch.first(*n));
        if (!payload || payload->size() != sizeof(Index) - (legacy ? 16U : 0U))
        {
            return;
        }
        std::size_t off = 0;
        Fields(
            [&](std::uint64_t& x) noexcept
            {
                x = off < payload->size()
                        ? foundation::read_little_endian_u64(payload->data() + off)
                        : 0;
                off += 8;
            });
    }
};

// All reads are confined to initial attachment. Dirty cache retries serialize the current model.
class BridgeCache
{
public:
    static constexpr std::size_t kOffset = 48U * 1024U;
    static constexpr std::size_t kSize = 16U * 1024U;
    static_assert(kOffset + kSize <= SystemPsramWorkspace::kAudioStreamBytes);
    static_assert(mail::MailInboxModel::kMaxPayloadBytes +
                      foundation::CheckpointHeader::kEncodedBytes <=
                  kSize);
    explicit BridgeCache(ShellBridgeDeps& deps) noexcept
        : m_sc(deps.storageClock)
        , m_outbox(deps.services.Outbox())
        , m_buf(std::span{deps.psramWorkspace.audioStreamScratch}.subspan(kOffset, kSize))
    {
    }
    bool Pending(std::uint64_t id) const noexcept { return m_outbox.FindById(id) != nullptr; }
    bool HasPrompt() const noexcept
    {
        for (std::size_t i = 0; i < m_outbox.Count(); ++i)
            if (m_outbox.At(i)->kind == svc::OutboxEntryKind::AiPrompt)
                return true;
        return false;
    }
    void Restore(Context& ctx) noexcept
    {
        if (m_live)
        {
            return;
        }
        m_live = &ctx;
        index.Load(m_sc, m_buf);
        if (!ctx.telegram->LoadState(m_buf).is_ok())
        {
            index.telegramCursor = index.telegramPosition = 0, index.messages = {};
        }
        if (!ctx.mail->LoadState(m_buf).is_ok())
        {
            index.mailCursor = 0, index.letters = {};
        }
        if (!ctx.rss->LoadState(m_buf).is_ok())
        {
            index.rssPosition = 0, index.feeds = {}, index.articles = {};
        }
        CommitCursors();
        (void)ctx.ai->LoadState(m_buf);
        auto& session = ctx.ai->Model();
        if (session.IsStreaming())
        {
            (void)session.CancelActiveStream();
        }
    }
    [[nodiscard]] std::uint64_t Cursor(Type type) const noexcept
    {
        return type == Type::TelegramDigest ? m_committedTelegram : m_committedMail;
    }
    std::uint64_t Position(Type type) const noexcept
    {
        return type == Type::TelegramDigest ? m_telegramPosition : m_rssPosition;
    }
    void Changed(Type type) noexcept
    {
        m_live->commsDirty = true;
        ++m_live->bridgeStatus.commsVersion;
        m_dirty |= 1U << static_cast<unsigned>(type);
    }
    void Notify(Text text) noexcept
    {
        (void)m_live->commsStatus.assign(text);
        m_live->commsDirty = true;
    }
    bool Flush() noexcept
    {
        if (!m_dirty)
        {
            return true;
        }
        m_dirty &= ~1U;
        Save(Type::TelegramDigest, *m_live->telegram);
        Save(Type::MailDigest, *m_live->mail);
        Save(Type::RssItem, *m_live->rss);
        Save(Type::AiChunk, *m_live->ai);
        if (!m_dirty && index.Save(m_sc, m_buf).is_ok())
        {
            CommitCursors();
            if (m_live->commsStatus.view() == "Cache write failed")
            {
                Notify({});
            }
            return true;
        }
        m_dirty |= 1U;
        Notify("Cache write failed");
        return false;
    }
    void Retry(std::uint64_t now) noexcept
    {
        if (m_dirty && now >= m_nextRetry)
        {
            m_nextRetry = now + 5000;
            (void)Flush();
        }
    }
    Index index{};

private:
    template <typename Binding> void Save(Type type, Binding& binding) noexcept
    {
        const auto bit = 1U << static_cast<unsigned>(type);
        if ((m_dirty & bit) && binding.SaveState(m_buf).is_ok())
        {
            m_dirty &= ~bit;
        }
    }
    void CommitCursors() noexcept
    {
        m_telegramPosition = index.telegramPosition;
        m_rssPosition = index.rssPosition;
        m_committedTelegram = index.telegramCursor;
        m_committedMail = index.mailCursor;
    }
    std::uint64_t m_telegramPosition{}, m_rssPosition{};
    std::uint64_t m_committedTelegram{}, m_committedMail{};
    TDeckStorageClock& m_sc;
    svc::OfflineOutboxStore& m_outbox;
    Buffer m_buf;
    Context* m_live{};
    std::uint64_t m_nextRetry{};
    unsigned m_dirty{};
};
} // namespace gbx::system_image::bridge
