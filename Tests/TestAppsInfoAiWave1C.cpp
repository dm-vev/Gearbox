/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestAppsInfoAiWave1C.cpp
 *
 * Unit tests for Wave 1C info and AI assistant application models.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>

#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"
#include "gbx/Applications/MailClient/MailInboxModel.hpp"
#include "gbx/Applications/RssReader/RssFeedStore.hpp"
#include "gbx/Foundation/Status.hpp"

namespace
{

int g_failures = 0;

void ExpectTrue(bool cond, const char* expr, int line) noexcept
{
    if (!cond)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL line %d: %s\n", line, expr));
        ++g_failures;
    }
}

#define CHECK(expr) ExpectTrue((expr), #expr, __LINE__)

void TestMailInboxModel()
{
    using namespace gbx::apps::mail_client;

    MailInboxModel mail{};
    MailMessage msg{};
    msg.folder = MailFolder::Inbox;
    msg.timestampMs = 1000ULL;
    CHECK(msg.sender.assign("alice@example.org"));
    CHECK(msg.subject.assign("T-Deck Sync Report"));
    CHECK(msg.snippet.assign("All packets delivered cleanly."));
    CHECK(mail.AddMessage(msg).is_ok());
    CHECK(mail.MessageCount() == 1U);
    CHECK(mail.GetFolderCounts().inboxUnread == 1U);

    CHECK(mail.SetRead(1U, true).is_ok());
    CHECK(mail.ToggleStar(1U).is_ok());
    CHECK(mail.GetFolderCounts().inboxUnread == 0U);
    CHECK(mail.FindMessage(1U)->IsStarred());

    std::array<std::uint32_t, 4U> ids{};
    CHECK(mail.Search("sync", ids) == 1U);

    CHECK(mail.SetDraft("bob@example.org", "Re: Sync", "Acknowledged").is_ok());
    const auto qid = mail.QueueDraftForSend(2000ULL);
    CHECK(qid.has_value());
    CHECK(mail.OutboxCount() == 1U);
    CHECK(mail.MarkQueuedSent(qid.value(), 2500ULL).is_ok());
    CHECK(mail.OutboxCount() == 0U);
    CHECK(mail.GetFolderCounts().sent == 1U);

    std::array<std::uint8_t, MailInboxModel::kMaxPayloadBytes + 64U> env{};
    const auto saved = mail.SaveCheckpoint(env);
    CHECK(saved.has_value());

    MailInboxModel restored{};
    CHECK(restored.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()})
              .is_ok());
    CHECK(restored.MessageCount() == 2U);

    env[saved.value() - 1U] ^= 0xFFU;
    CHECK(!restored.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()})
               .is_ok());
    CHECK(restored.MessageCount() == 2U);
}

void TestRssFeedStore()
{
    using namespace gbx::apps::rss_reader;

    std::array<char, 64U> stripped{};
    const std::size_t n =
        RssFeedStore::StripHtmlSnippet("<p>Hello <b>Gearbox6</b> &amp; world</p>", stripped);
    CHECK(n > 0U);

    RssFeedStore rss{};
    const auto fid = rss.SubscribeFeed("Embedded Daily", "https://example.org/feed.xml");
    CHECK(fid.has_value());
    const auto aid =
        rss.PushArticle(fid.value(), "ESP32-S3 Update", "<p>Dual core notes</p>", 500ULL);
    CHECK(aid.has_value());
    CHECK(rss.TotalUnreadCount() == 1U);
    CHECK(rss.SetSaved(aid.value(), true).is_ok());
    CHECK(rss.SavedCount() == 1U);
    CHECK(rss.SetRead(aid.value(), true).is_ok());
    CHECK(rss.TotalUnreadCount() == 0U);

    std::array<std::uint32_t, 4U> ids{};
    CHECK(rss.FilterArticles(RssFilter{fid.value(), false, true}, ids) == 1U);

    std::array<std::uint8_t, RssFeedStore::kMaxPayloadBytes + 64U> env{};
    const auto saved = rss.SaveCheckpoint(env);
    CHECK(saved.has_value());

    RssFeedStore restored{};
    CHECK(restored.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()})
              .is_ok());
    CHECK(restored.FeedCount() == 1U);
    CHECK(restored.ArticleCount() == 1U);
    CHECK(restored.SavedCount() == 1U);

    env[saved.value() - 1U] ^= 0x33U;
    CHECK(!restored.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()})
               .is_ok());
    CHECK(restored.ArticleCount() == 1U);
}

void TestAiSessionModel()
{
    using namespace gbx::apps::ai_assistant;

    AiSessionModel ai{};
    CHECK(ai.SetModelPreset(AiModelPreset::FastLocal).is_ok());
    CHECK(ai.SetSystemPromptTag("concise-ops").is_ok());
    CHECK(ai.SetTokenBudget(512U).is_ok());

    // Offline prompt gets queued instead of dropped.
    ai.SetOnline(false);
    const auto off = ai.SubmitUserPrompt("Summarize mesh log", 100ULL);
    CHECK(off.has_value() && off.value().queuedOffline);
    CHECK(ai.QueuedPromptCount() == 1U);

    QueuedPrompt drained{};
    CHECK(ai.DrainNextQueuedPrompt(&drained).is_ok());
    CHECK(drained.text.view() == "Summarize mesh log");
    CHECK(ai.QueuedPromptCount() == 0U);

    // Online turn + streaming assistant response.
    ai.SetOnline(true);
    const auto on = ai.SubmitUserPrompt("Status?", 200ULL);
    CHECK(on.has_value() && !on.value().queuedOffline);
    CHECK(ai.BeginAssistantStream(210ULL).has_value());
    CHECK(ai.IsStreaming());
    CHECK(ai.AppendStreamChunk("Battery 92%. ", 4U).is_ok());
    CHECK(ai.AppendStreamChunk("LoRa nominal.", 4U).is_ok());
    CHECK(ai.FinishAssistantStream().is_ok());
    CHECK(!ai.IsStreaming());
    CHECK(ai.TurnCount() == 2U);
    CHECK(ai.UsedTokens() > 0U);

    std::array<std::uint8_t, AiSessionModel::kMaxPayloadBytes + 64U> env{};
    const auto saved = ai.SaveCheckpoint(env);
    CHECK(saved.has_value());

    AiSessionModel restored{};
    CHECK(restored.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()})
              .is_ok());
    CHECK(restored.TurnCount() == 2U);
    CHECK(restored.GetModelPreset() == AiModelPreset::FastLocal);

    env[saved.value() - 1U] ^= 0xAAU;
    CHECK(!restored.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()})
               .is_ok());
    CHECK(restored.TurnCount() == 2U);
}

} // namespace

int main()
{
    TestMailInboxModel();
    TestRssFeedStore();
    TestAiSessionModel();
    if (g_failures != 0)
    {
        static_cast<void>(std::fprintf(stderr, "TestAppsInfoAiWave1C FAILED (%d)\n", g_failures));
        return 1;
    }
    static_cast<void>(std::printf("TestAppsInfoAiWave1C PASSED\n"));
    return 0;
}
