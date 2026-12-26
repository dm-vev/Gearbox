/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestAppsCoreWave1A.cpp
 *
 * Unit tests for Wave 1A core applications (Terminal, FileManager, Settings).
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

#include "gbx/Api/Application/ServiceCapability.hpp"
#include "gbx/Applications/FileManager/FileBrowserModel.hpp"
#include "gbx/Applications/Launcher/LauncherModel.hpp"
#include "gbx/Applications/Profiles/ProfileSwitcherModel.hpp"
#include "gbx/Applications/Shell/ShellCommandRunner.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Status.hpp"

namespace
{

int gFailures = 0;

void Check(bool condition, const char* expr, int line) noexcept
{
    if (!condition)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL line %d: %s\n", line, expr));
        ++gFailures;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

[[nodiscard]] bool ReadFileSnippet(const char* path, std::span<char> buffer,
                                   std::size_t& outLen) noexcept
{
    std::FILE* fp = std::fopen(path, "rb");
    if (fp == nullptr)
    {
        return false;
    }
    outLen = std::fread(buffer.data(), 1U, buffer.size(), fp);
    const int rc = std::fclose(fp);
    return rc == 0 && outLen > 0U && outLen < buffer.size();
}

struct ManifestSpec
{
    const char* path;
    const char* appId;
    const char* checkpointMagic;
};

void ValidateCapabilities(std::string_view text) noexcept
{
    const std::size_t keyPos = text.find("\"capabilities\"");
    CHECK(keyPos != std::string_view::npos);
    const std::size_t openBracket =
        (keyPos != std::string_view::npos) ? text.find('[', keyPos) : std::string_view::npos;
    const std::size_t closeBracket = (openBracket != std::string_view::npos)
                                         ? text.find(']', openBracket)
                                         : std::string_view::npos;
    CHECK(openBracket != std::string_view::npos && closeBracket != std::string_view::npos);
    if (openBracket == std::string_view::npos || closeBracket == std::string_view::npos)
    {
        return;
    }
    const std::string_view section = text.substr(openBracket + 1U, closeBracket - openBracket - 1U);
    std::size_t pos = 0U;
    std::size_t count = 0U;
    while (pos < section.size())
    {
        const std::size_t q1 = section.find('"', pos);
        if (q1 == std::string_view::npos)
        {
            break;
        }
        const std::size_t q2 = section.find('"', q1 + 1U);
        CHECK(q2 != std::string_view::npos);
        if (q2 == std::string_view::npos)
        {
            break;
        }
        const std::string_view slug = section.substr(q1 + 1U, q2 - q1 - 1U);
        CHECK(gbx::api::application::parse_service_capability(slug).has_value());
        ++count;
        pos = q2 + 1U;
    }
    CHECK(count > 0U);
}

void ValidateManifest(const ManifestSpec& spec, std::span<char> buf) noexcept
{
    std::size_t len = 0U;
    CHECK(ReadFileSnippet(spec.path, buf, len));
    const std::string_view text{buf.data(), len};
    CHECK(text.starts_with("{"));
    CHECK(text.find("\"app_id\"") != std::string_view::npos);
    CHECK(text.find(spec.appId) != std::string_view::npos);
    CHECK(text.find("\"display_title_en\"") != std::string_view::npos);
    CHECK(text.find("\"display_title_ru\"") != std::string_view::npos);
    CHECK(text.find("\"version\"") != std::string_view::npos);
    CHECK(text.find("\"kind\"") != std::string_view::npos);
    CHECK(text.find("\"category\"") != std::string_view::npos);
    CHECK(text.find("\"psram_quota_bytes\"") != std::string_view::npos);
    CHECK(text.find("\"main_thread_stack_bytes\"") != std::string_view::npos);
    CHECK(text.find("\"checkpoint_supported\"") != std::string_view::npos);
    CHECK(text.find("\"checkpoint_magic\"") != std::string_view::npos);
    CHECK(text.find(spec.checkpointMagic) != std::string_view::npos);
    CHECK(text.find("\"directory_scopes\"") != std::string_view::npos);
    CHECK(text.find("cap:kernel") == std::string_view::npos);
    CHECK(text.find("\"psramQuotaBytes\"") == std::string_view::npos);
    CHECK(text.find("\"storage_scopes\"") == std::string_view::npos);
    ValidateCapabilities(text);
}

void TestManifests() noexcept
{
    constexpr std::array<ManifestSpec, 18U> kManifests = {{
        {"Applications/AiAssistant/manifest.json", "\"gbx.ai\"", "\"0x47414931\""},
        {"Applications/BookReader/manifest.json", "\"gbx.book_reader\"", "\"0x424F4F4B\""},
        {"Applications/Emulators/manifest.json", "\"gbx.emulators\"", "\"0x43485038\""},
        {"Applications/FileManager/manifest.json", "\"gbx.files\"", "\"0x464D4752\""},
        {"Applications/Launcher/manifest.json", "\"gbx.launcher\"", "\"0x4C4E4348\""},
        {"Applications/MailClient/manifest.json", "\"gbx.mail\"", "\"0x474D4C31\""},
        {"Applications/MediaPlayer/manifest.json", "\"gbx.media_player\"", "\"0x4D444B36\""},
        {"Applications/MeshCommunicator/manifest.json", "\"gbx.mesh\"", "\"0x434D4247\""},
        {"Applications/NativeGames/manifest.json", "\"gbx.native_games\"", "\"0x47414D45\""},
        {"Applications/OfflineMaps/manifest.json", "\"gbx.offline_maps\"", "\"0x4D415053\""},
        {"Applications/PocketPim/manifest.json", "\"gbx.pocket_pim\"", "\"0x50494D31\""},
        {"Applications/Profiles/manifest.json", "\"gbx.profiles\"", "\"0x50524F46\""},
        {"Applications/Roguelike/manifest.json", "\"gbx.roguelike\"", "\"0x524F4755\""},
        {"Applications/RssReader/manifest.json", "\"gbx.rss\"", "\"0x47525331\""},
        {"Applications/SecurityVault/manifest.json", "\"gbx.security_vault\"", "\"0x564C5436\""},
        {"Applications/Shell/manifest.json", "\"gbx.shell\"", "\"0x53484C4C\""},
        {"Applications/TelegramCommunicator/manifest.json", "\"gbx.telegram\"", "\"0x47544C47\""},
        {"Applications/Terminal/manifest.json", "\"gbx.terminal\"", "\"0x5445524D\""},
    }};
    std::array<char, 2048U> buf{};
    for (const auto& spec : kManifests)
    {
        ValidateManifest(spec, buf);
    }
}

void TestLauncherModel() noexcept
{
    using gbx::apps::launcher::LauncherModel;
    using gbx::apps::launcher::Locale;
    using gbx::apps::launcher::SearchResult;

    LauncherModel model{};
    CHECK(model.EntryCount() == 18U);
    CHECK(model.SelectedIndex() == 0U);
    model.MoveCursor(3, 1);
    CHECK(model.SelectedRow() == 1U && model.SelectedColumn() == 3U && model.SelectedIndex() == 7U);
    model.MoveCursor(10, 10);
    CHECK(model.SelectedIndex() == 17U);
    model.MoveCursor(-10, -10);
    CHECK(model.SelectedIndex() == 0U);
    CHECK(model.SelectIndex(18U).code() == gbx::foundation::StatusCode::OutOfRange);

    const auto* byShortcut = model.FindByShortcut('t');
    CHECK(byShortcut != nullptr && byShortcut->id == "gbx.telegram");
    model.SetLocale(Locale::Russian);
    CHECK(model.TitleFor(1U) == "Телеграм");
    model.SetLocale(Locale::English);
    CHECK(model.TitleFor(1U) == "Telegram");

    CHECK(model.SetUnreadCount("gbx.mesh", 4U).is_ok());
    CHECK(model.SetUnreadCount("gbx.telegram", 9U).is_ok());
    CHECK(model.SetUnreadCount("gbx.missing", 1U).code() == gbx::foundation::StatusCode::NotFound);
    CHECK(model.TotalUnreadCount() == 13U);

    std::array<SearchResult, 8U> results{};
    const std::size_t nExact = model.Search("Mail", results);
    CHECK(nExact >= 1U && model.EntryAt(results[0].catalogIndex)->id == "gbx.mail");
    const std::size_t nRu = model.Search("Почта", results);
    CHECK(nRu == 1U && model.EntryAt(results[0].catalogIndex)->id == "gbx.mail");
    const std::size_t nShort = model.Search("g", results);
    CHECK(nShort >= 1U && model.EntryAt(results[0].catalogIndex)->id == "gbx.maps");
    const std::size_t nEmpty = model.Search("   ", results);
    CHECK(nEmpty == 0U);

    CHECK(model.SetSearchQuery("mesh").is_ok());
    CHECK(model.SelectIndex(5U).is_ok());
    model.SetLocale(Locale::Russian);

    std::array<std::uint8_t, 1200U> env{};
    const auto saved = model.SaveCheckpoint(env);
    CHECK(saved.has_value());

    LauncherModel restored{};
    const auto badMagic = env;
    auto tampered = env;
    tampered[0] ^= 0xFFU;
    CHECK(restored.RestoreCheckpoint({tampered.data(), saved.value()}).code() ==
          gbx::foundation::StatusCode::InvalidPackageMagic);
    tampered = badMagic;
    tampered[saved.value() - 1U] ^= 0x55U;
    CHECK(restored.RestoreCheckpoint({tampered.data(), saved.value()}).code() ==
          gbx::foundation::StatusCode::ChecksumMismatch);
    CHECK(restored.TotalUnreadCount() == 0U);

    CHECK(restored.RestoreCheckpoint({env.data(), saved.value()}).is_ok());
    CHECK(restored.CurrentLocale() == Locale::Russian);
    CHECK(restored.SelectedIndex() == 5U);
    CHECK(restored.SearchQuery() == "mesh");
    CHECK(restored.TotalUnreadCount() == 13U);
}

void TestFileBrowserModel() noexcept
{
    using gbx::apps::file_manager::ClipboardOp;
    using gbx::apps::file_manager::FileBrowserModel;
    using gbx::apps::file_manager::SortMode;
    using gbx::foundation::StatusCode;

    FileBrowserModel fm{};
    CHECK(fm.CurrentPath() == "/sd");
    CHECK(fm.VisibleCount() == 4U);
    CHECK(fm.NavigateTo("/sd/../flash").code() == StatusCode::AccessDenied);
    CHECK(fm.NavigateTo("sd/apps").code() == StatusCode::InvalidArgument);
    CHECK(fm.NavigateTo("/sd\\apps").code() == StatusCode::AccessDenied);
    CHECK(fm.NavigateTo("/unknown").code() == StatusCode::NotFound);

    CHECK(fm.NavigateTo("/sd/apps").is_ok());
    std::array<char, 128U> crumbs{};
    const std::size_t crumbLen = fm.FormatBreadcrumbs(crumbs);
    CHECK(crumbLen > 0U && (std::string_view{crumbs.data(), crumbLen} == "/ > sd > apps"));
    CHECK(fm.NavigateUp().is_ok() && fm.CurrentPath() == "/sd");
    CHECK(fm.NavigateUp().is_ok() && fm.CurrentPath() == "/");
    CHECK(fm.VisibleCount() == 5U);
    CHECK(fm.NavigateUp().code() == StatusCode::OutOfRange);

    CHECK(fm.NavigateTo("/sd").is_ok());
    fm.SetSortMode(SortMode::NameDesc);
    CHECK(fm.VisibleEntryAt(0U)->name.view() == "notes");
    fm.SetSortMode(SortMode::SizeDesc);
    CHECK(fm.VisibleEntryAt(3U)->name.view() == "README.md");

    CHECK(fm.CreateDirectory("work").is_ok());
    CHECK(fm.CreateDirectory("../evil").code() == StatusCode::InvalidArgument);
    CHECK(fm.ToggleSelection("/sd/README.md").is_ok());
    CHECK(fm.SelectedCount() == 1U);

    CHECK(fm.StageCopy("/sd/README.md").is_ok());
    CHECK(fm.ActiveClipboardOp() == ClipboardOp::Copy);
    CHECK(fm.NavigateTo("/flash").is_ok());
    CHECK(fm.PasteIntoCurrent().code() == StatusCode::ReadOnlyFileSystem);
    CHECK(fm.DeleteEntry("/flash/kernel.bin").code() == StatusCode::ReadOnlyFileSystem);
    CHECK(fm.NavigateTo("/sd/work").is_ok());
    CHECK(fm.PasteIntoCurrent().is_ok());
    CHECK(fm.VisibleCount() == 1U && fm.VisibleEntryAt(0U)->name.view() == "README.md");
    CHECK(fm.PasteIntoCurrent().code() == StatusCode::AlreadyExists);

    CHECK(fm.StageMove("/sd/notes").is_ok());
    CHECK(fm.NavigateTo("/sd/notes").is_ok());
    CHECK(fm.PasteIntoCurrent().code() == StatusCode::InvalidArgument);
    CHECK(fm.NavigateTo("/sd/work").is_ok());
    CHECK(fm.PasteIntoCurrent().is_ok());
    CHECK(fm.ActiveClipboardOp() == ClipboardOp::None);
    CHECK(fm.DeleteEntry("/sd/work/README.md").is_ok());

    std::array<std::uint8_t, 1600U> env{};
    const auto saved = fm.SaveCheckpoint(env);
    CHECK(saved.has_value());
    CHECK(fm.StageCopy("/sd/README.md").is_ok());

    FileBrowserModel restored{};
    CHECK(restored.RestoreCheckpoint({env.data(), saved.value() - 2U}).code() ==
          StatusCode::CheckpointCorrupt);
    CHECK(restored.RestoreCheckpoint({env.data(), saved.value()}).is_ok());
    CHECK(restored.CurrentPath() == "/sd/work");
    CHECK(restored.CurrentSortMode() == SortMode::SizeDesc);
    CHECK(restored.SelectedCount() == 1U);
}

void TestShellCommandRunner() noexcept
{
    using gbx::apps::shell::ShellCommandRunner;
    using gbx::foundation::StaticString;
    using gbx::foundation::StatusCode;

    std::array<StaticString<ShellCommandRunner::kMaxArgBytes>, ShellCommandRunner::kMaxArgs> args{};
    const auto tokOk = ShellCommandRunner::Tokenize("echo \"hello world\" 'a b'", args);
    CHECK(tokOk.has_value() && tokOk.value() == 3U);
    CHECK(args[1].view() == "hello world" && args[2].view() == "a b");
    CHECK(ShellCommandRunner::Tokenize("echo \"unclosed", args).error().code() ==
          StatusCode::MalformedPayload);

    ShellCommandRunner sh{};
    sh.SetUptimeMs(42500ULL);
    sh.SetActiveProfile("Eco");
    sh.SetActiveRadio("Meshtastic");
    sh.SetFreeMemoryBytes(120000U, 4000000U);

    std::array<char, 256U> out{};
    const auto run = [&](std::string_view cmd) -> std::string_view
    {
        const auto res = sh.Execute(cmd, out);
        CHECK(res.has_value());
        return res.has_value() ? std::string_view{out.data(), res.value()} : std::string_view{};
    };

    CHECK(run("help").find("uptime") != std::string_view::npos);
    CHECK(run("pwd") == "/sd\n");
    CHECK(run("ls").find("README.md") != std::string_view::npos);
    CHECK(run("cd apps") == "" && sh.WorkingDirectory() == "/sd/apps");
    CHECK(run("cd ../..") == "" && sh.WorkingDirectory() == "/");
    CHECK(run("cat /sys/version").find("Gearbox6") != std::string_view::npos);
    CHECK(run("ps").find("meshd") != std::string_view::npos);
    CHECK(run("free").find("120000") != std::string_view::npos);
    CHECK(run("uptime") == "up 42s\n");
    CHECK(run("profile") == "Eco\n");
    CHECK(run("radio") == "Meshtastic\n");
    CHECK(run("echo \"hi there\"") == "hi there\n");
    CHECK(run("clear") == "" && sh.ConsumeClearRequested());
    CHECK(!sh.ConsumeClearRequested());
    CHECK(sh.Execute("unknown_cmd", out).error().code() == StatusCode::NotFound);

    CHECK(sh.HistoryPrev() == "unknown_cmd");
    CHECK(sh.HistoryPrev() == "clear");
    CHECK(sh.HistoryNext() == "unknown_cmd");
    CHECK(sh.HistoryNext().empty());

    std::array<std::uint8_t, 2600U> env{};
    const auto saved = sh.SaveCheckpoint(env);
    CHECK(saved.has_value());

    ShellCommandRunner restored{};
    CHECK(restored.RestoreCheckpoint({env.data(), saved.value()}).is_ok());
    CHECK(restored.WorkingDirectory() == "/");
    CHECK(restored.HistoryCount() == sh.HistoryCount());
    const auto profRes = restored.Execute("profile", out);
    CHECK(profRes.has_value() && (std::string_view{out.data(), profRes.value()} == "Eco\n"));
}

void TestProfileSwitcherModel() noexcept
{
    using gbx::apps::profiles::ProfileId;
    using gbx::apps::profiles::ProfileSwitcherModel;
    using gbx::foundation::StatusCode;

    ProfileSwitcherModel pm{};
    CHECK(pm.ActiveProfile() == ProfileId::Normal);
    CHECK(ProfileSwitcherModel::ParseProfileName("eco").value() == ProfileId::Eco);
    CHECK(ProfileSwitcherModel::ParseProfileName("В самолёте").value() == ProfileId::Airplane);
    CHECK(ProfileSwitcherModel::ParseProfileName("bogus").error().code() == StatusCode::NotFound);

    pm.SetProfile(ProfileId::Outdoor);
    CHECK((pm.PolicyFlags() & ProfileSwitcherModel::kFlagHighBacklight) != 0U);
    CHECK((pm.PolicyFlags() & ProfileSwitcherModel::kFlagAudioAlerts) != 0U);

    CHECK(pm.ActivateTimedSilent(1000ULL, 0ULL).code() == StatusCode::InvalidArgument);
    CHECK(pm.ActivateTimedSilent(UINT64_MAX - 10ULL, 20ULL).code() == StatusCode::OutOfRange);
    CHECK(pm.ActivateTimedSilent(1000ULL, 60000ULL).is_ok());
    CHECK(pm.ActiveProfile() == ProfileId::Silent);
    CHECK(pm.IsTimedOverrideActive());
    CHECK(pm.FallbackProfile() == ProfileId::Outdoor);
    CHECK(pm.RemainingOverrideMs(11000ULL) == 50000ULL);
    CHECK((pm.PolicyFlags() & ProfileSwitcherModel::kFlagAudioAlerts) == 0U);
    CHECK(!pm.Tick(60999ULL));
    CHECK(pm.Tick(61000ULL));
    CHECK(pm.ActiveProfile() == ProfileId::Outdoor);
    CHECK(!pm.IsTimedOverrideActive());

    pm.SetProfile(ProfileId::Eco);
    CHECK((pm.PolicyFlags() & ProfileSwitcherModel::kFlagWifiAutoSync) == 0U);
    CHECK((pm.PolicyFlags() & ProfileSwitcherModel::kFlagWifiBurst) != 0U);
    CHECK((pm.PolicyFlags() & ProfileSwitcherModel::kFlagEcoBacklight) != 0U);

    pm.SetProfile(ProfileId::Airplane);
    CHECK(
        (pm.PolicyFlags() & (ProfileSwitcherModel::kFlagLoraRx | ProfileSwitcherModel::kFlagLoraTx |
                             ProfileSwitcherModel::kFlagWifiBurst)) == 0U);

    pm.SetProfile(ProfileId::Normal);
    CHECK(pm.ActivateTimedSilent(5000ULL, 30000ULL).is_ok());
    std::array<std::uint8_t, 128U> env{};
    const auto saved = pm.SaveCheckpoint(env);
    CHECK(saved.has_value());

    ProfileSwitcherModel restored{};
    auto bad = env;
    bad[gbx::foundation::CheckpointHeader::kEncodedBytes] = 99U;
    CHECK(restored.RestoreCheckpoint({bad.data(), saved.value()}).code() ==
          StatusCode::ChecksumMismatch);
    CHECK(restored.RestoreCheckpoint({env.data(), saved.value()}).is_ok());
    CHECK(restored.ActiveProfile() == ProfileId::Silent);
    CHECK(restored.FallbackProfile() == ProfileId::Normal);
    CHECK(restored.IsTimedOverrideActive());
    CHECK(restored.OverrideExpiresAtMs() == 35000ULL);
    restored.CancelTimedOverride();
    CHECK(restored.ActiveProfile() == ProfileId::Normal);
}

} // namespace

int main()
{
    TestManifests();
    TestLauncherModel();
    TestFileBrowserModel();
    TestShellCommandRunner();
    TestProfileSwitcherModel();
    if (gFailures != 0)
    {
        static_cast<void>(
            std::fprintf(stderr, "TestAppsCoreWave1A FAILED with %d failure(s)\n", gFailures));
        return 1;
    }
    static_cast<void>(std::printf("TestAppsCoreWave1A PASSED\n"));
    return 0;
}
