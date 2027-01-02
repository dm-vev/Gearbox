// Layer: Tests | Security Vault live UI, storage and policy regression checks
#include "../Applications/DesktopShell/src/DesktopShellVault.hpp"
#include "gbx/Api/UserInterface/ClipboardBuffer.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
using namespace gbx::apps::desktop_shell;
using namespace gbx::apps::desktop_shell::views::vault_ui;
using namespace gbx::apps::security_vault;
using namespace gbx::foundation;
using Clip = gbx::api::user_interface::ClipboardBuffer;
namespace sec = gbx::api::security;

void Require(bool pass, int line)
{
    if (!pass)
    {
        std::fprintf(stderr, "Vault check failed on line %d\n", line);
        std::abort();
    }
}
#define CHECK(expr) Require((expr), __LINE__)

struct Memory
{
    struct File
    {
        std::array<std::uint8_t, 9000> data{};
        std::size_t len{};
    };
    File current{}, legacy{}, exchange{};
    bool failRead{}, failWrite{}, failSettings{};
    std::size_t writes{};
    LiveSettingsSnapshot saved{};
    DesktopShellLiveContext live{};
    VaultFileHooks hooks{this, Write, Read, Erase};
    DesktopShell sh{};
    std::uint64_t now{100};

    File& At(Text path)
    {
        if (path == VaultStore::kExchange)
            return exchange;
        if (path == VaultStore::kLegacy)
            return legacy;
        CHECK(path == "/sd/vault/vault.enc");
        return current;
    }

    static Expected<std::size_t> Read(void* ctx, Text path, std::span<std::uint8_t> dst) noexcept
    {
        auto& m = *static_cast<Memory*>(ctx);
        if (m.failRead)
            return unexpected(Status{StatusCode::InputOutputError});
        auto& f = m.At(path);
        if (!f.len)
            return unexpected(Status{StatusCode::NotFound});
        if (f.len > dst.size())
            return unexpected(Status{StatusCode::BufferTooSmall});
        std::copy_n(f.data.data(), f.len, dst.data());
        return f.len;
    }

    static Status Write(void* ctx, Text path, std::span<const std::uint8_t> src) noexcept
    {
        auto& m = *static_cast<Memory*>(ctx);
        if (m.failWrite)
            return StatusCode::NoSpaceLeft;
        ++m.writes;
        auto& f = m.At(path);
        CHECK(src.size() <= f.data.size());
        f.len = src.size();
        std::copy_n(src.data(), f.len, f.data.data());
        return Status::ok();
    }

    static Status Erase(void* ctx, Text path) noexcept
    {
        static_cast<Memory*>(ctx)->At(path) = {};
        return Status::ok();
    }

    Memory()
    {
        live.hostCtx = this;
        live.vaultHooks = &hooks;
        live.persistSettings = [](void* raw, const LiveSettingsSnapshot& snapshot) noexcept
        {
            auto& m = *static_cast<Memory*>(raw);
            m.live.settingsSaved = !m.failSettings;
            if (!m.failSettings)
                m.saved = snapshot;
        };
        sh.BindLiveContext(&live);
        Open();
    }
    Bundle& State() { return *sh.ActiveStateAs<Bundle>(); }
    void Open() { sh.OpenApp(ActiveAppId::SecurityVault, now); }
    void Press(Key key = Key::Enter, char c = 0) { sh.HandleInput({key, c, true}, now); }
    void Type(Text text)
    {
        for (char c : text)
            Press(Key::Char, c);
    }
    void Submit(Text text)
    {
        Type(text);
        Press();
    }
    void Create()
    {
        Submit("4682");
        Submit("4682");
        CHECK(State().mode == Mode::List && current.len);
    }
    void Add()
    {
        Type("a");
        Submit("Email & web");
        Submit("alice");
        Submit("pass&word");
        Submit("JBSWY3DPEHPK3PXP");
        Press(Key::Backspace);
        Press(Key::Backspace);
        Submit("45");
        Press(Key::Backspace);
        Submit("8");
        CHECK(State().mode == Mode::List && State().count > 0);
    }
};

void TestSetup()
{
    Memory m;
    CHECK(m.State().mode == Mode::Setup && m.writes == 0);
    m.Submit("gearbox");
    CHECK(m.State().mode == Mode::Setup);
    m.Submit("4682");
    m.Submit("3185");
    CHECK(!m.writes && m.State().mode == Mode::Setup);
    m.Create();
    m.Open();
    CHECK(m.State().mode == Mode::Unlock);
    m.Press();
    m.Submit("gearbox");
    m.Submit("9999");
    m.Submit("9999");
    CHECK(m.sh.Attempts().failures == 3);
    m.Open();
    m.Submit("4682");
    CHECK(m.State().mode == Mode::Unlock && m.sh.Attempts().failures == 3);
    m.now += 5000;
    m.Submit("4682");
    CHECK(m.sh.Attempts().failures == 0 && m.State().mode == Mode::List);
    m.Add();
    m.Type("p");
    m.Submit("9999");
    CHECK(m.State().mode == Mode::Unlock);
    m.Submit("4682");
    m.Type("p");
    m.Submit("4682");
    m.Submit("5581");
    m.Submit("5581");
    CHECK(m.State().mode == Mode::Unlock);
    m.Open();
    m.Submit("4682");
    CHECK(m.State().mode == Mode::Unlock);
    m.Submit("5581");
    CHECK(m.State().count == 1);
    CredentialRecord rec{};
    CHECK(m.State().vault.PeekEntry(0, rec).is_ok() && rec.secret.view() == "pass&word");
    m.now += 30000;
    m.sh.Tick(m.now);
    std::array<std::uint16_t, DesktopShell::kFramebufferPixels> pixels{};
    m.sh.Render(pixels);
    m.now += 30000;
    m.sh.Tick(m.now);
    CHECK(m.State().mode == Mode::Unlock);
}

void TestFiles()
{
    Memory m;
    m.live.vaultHooks = nullptr;
    m.Open();
    CHECK(m.State().mode == Mode::Blocked);
    m.live.vaultHooks = &m.hooks;
    m.failRead = true;
    m.Open();
    CHECK(m.State().mode == Mode::Blocked);
    m.failRead = false;
    m.current.len = 4;
    m.Open();
    m.Type("asl");
    m.Press();
    CHECK(!m.writes && m.State().mode == Mode::Blocked);
    m.current.len = 0;
    m.Open();
    m.Submit("4682");
    m.current.len = 4;
    m.Submit("4682");
    CHECK(!m.writes && m.State().mode == Mode::Blocked);
    m.current.len = 0;
    m.Open();
    m.Create();
    m.Add();
    const auto backup = m.current;
    m.failWrite = true;
    m.Type("d");
    m.Press();
    CHECK(m.State().mode == Mode::Blocked && m.current.data == backup.data);
    m.failWrite = false;
    m.Open();
    m.Submit("4682");
    m.current.data[2] ^= 1;
    m.Type("d");
    m.Press();
    CHECK(m.State().mode == Mode::Blocked && m.writes == 2);
    m.legacy = backup;
    m.current = {};
    m.Open();
    m.Submit("4682");
    CHECK(m.State().mode == Mode::NewPin && m.legacy.len && !m.current.len);
    m.Submit("9671");
    m.Submit("9671");
    CHECK(m.current.len && !m.legacy.len);
    m.Submit("9671");
    CHECK(m.State().count == 1);
    m.failWrite = true;
    m.Type("p");
    m.Submit("9671");
    m.Submit("6633");
    m.Submit("6633");
    CHECK(m.State().mode == Mode::Blocked);
    m.Open();
    m.Submit("9671");
    CHECK(m.State().count == 1);
}

void TestEntries()
{
    Memory m;
    m.Create();
    m.Add();
    m.Open();
    m.Submit("4682");
    m.Type("c");
    CHECK(Clip::empty());
    LiveWallClockSnapshot clock{};
    clock.synced = true;
    clock.utcEpochSeconds = 1800000000;
    m.sh.SetLiveWallClock(clock);
    m.Type("c");
    CredentialRecord rec{};
    CHECK(m.State().vault.PeekEntry(0, rec).is_ok());
    CHECK(rec.totpPeriodSeconds == 45 && rec.totpDigits == 8 && rec.username.view() == "alice");
    const auto expected =
        TotpVaultPersistence::GenerateTotp({rec.totpSecret.data(), rec.totpSecretLen},
                                           clock.utcEpochSeconds, TotpHashAlgorithm::Sha1, 45, 8);
    std::array<char, 10> digits{};
    std::snprintf(digits.data(), digits.size(), "%08u", static_cast<unsigned>(*expected));
    CHECK(Clip::read() == digits.data());
    m.Press(Key::Tab);
    m.Type("e");
    m.Submit("!");
    m.Press();
    m.Submit("2");
    m.Press();
    m.Press();
    m.Press();
    CHECK(m.State().count == 1);
    m.Type("c");
    CHECK(Clip::read() == "pass&word2");
    m.Press(Key::Back);
    m.sh.Tick(m.now + 29999);
    CHECK(!Clip::empty());
    m.now += 30000;
    m.sh.Tick(m.now);
    CHECK(Clip::empty());
    m.Open();
    m.Submit("4682");
    m.Submit("xfile-pass");
    CHECK(m.exchange.len > 0);
    const auto before = m.writes;
    m.Submit("xnew-pass");
    CHECK(m.State().mode == Mode::Replace && m.writes == before);
    m.Press(Key::Back);
    m.Press(Key::Tab);
    m.Type("d");
    m.Press(Key::Back);
    CHECK(m.State().count == 1);
    m.Type("d");
    m.Press();
    CHECK(m.State().count == 0);
    m.Submit("ibad");
    CHECK(m.State().mode == Mode::Unlock);
    m.Submit("4682");
    m.Submit("ifile-pass");
    m.Open();
    m.Submit("4682");
    CHECK(m.State().count == 1 && m.State().vault.PeekEntry(0, rec).is_ok());
    CHECK(rec.secret.view() == "pass&word2" && rec.label.view() == "Email & web!");
    CHECK(rec.totpDigits == 8 && rec.totpPeriodSeconds == 45 && rec.hasTotp);
    m.Press(Key::Tab);
    m.Type("c");
    m.Type("l");
    CHECK(Clip::empty());
}

void TestPolicy()
{
    Memory m;
    m.Create();
    m.Add();
    m.Press(Key::Tab);
    m.Press(Key::Tab);
    m.failSettings = true;
    m.Press();
    CHECK(m.sh.Security().policy.lockMinutes == 1);
    m.failSettings = false;
    m.Press();
    m.Press(Key::Down);
    m.Press();
    m.Press();
    CHECK(m.saved.policy.lockMinutes == 2 && m.saved.policy.clipboardSeconds == 15);
    m.Press(Key::Down);
    m.Press();
    CHECK(m.sh.Security().policy.wipeFailures == 0);
    m.Press();
    CHECK(m.saved.policy.wipeFailures == 5);
    m.Press(Key::Tab);
    m.Press(Key::Tab);
    m.Type("c");
    m.now += 15000;
    m.sh.Tick(m.now - 1);
    CHECK(!Clip::empty());
    m.sh.Tick(m.now);
    CHECK(Clip::empty());
    m.sh.Tick(m.now + 104999);
    CHECK(m.State().mode == Mode::List);
    m.now += 105000;
    m.sh.Tick(m.now);
    CHECK(m.State().mode == Mode::Unlock);
    for (int i = 0; i < 5; ++i)
    {
        if (i < 4)
            CHECK(m.current.len);
        m.Submit("3333");
        m.now += 300001;
    }
    CHECK(!m.current.len && m.State().mode == Mode::Blocked);
}

void TestCapacity()
{
    Memory m;
    m.Create();
    m.Add();
    m.Add();
    m.Submit("xfile-pass");
    for (int i = 0; i < 5; ++i)
        m.Add();
    const auto original = m.current;
    m.Submit("ifile-pass");
    CHECK(m.State().mode == Mode::Unlock && m.current.data == original.data);
    m.Submit("4682");
    CHECK(m.State().count == 7);
    m.Add();
    m.Type("e");
    m.Submit("2");
    m.Press();
    m.Press();
    m.Submit("-");
    m.Press();
    m.Press();
    CredentialRecord rec{};
    CHECK(m.State().count == 8 && m.State().vault.PeekEntry(0, rec).is_ok() && !rec.hasTotp);
    m.Open();
    m.Submit("4682");
    CHECK(m.State().vault.PeekEntry(0, rec).is_ok() && rec.label.view() == "Email & web2");
    m.Type("e");
    m.Press();
    m.Press();
    m.Press();
    m.Submit("invalid!");
    m.Press();
    m.Press();
    CHECK(m.State().mode == Mode::Editor);
    m.Press(Key::Back);
    CHECK(m.State().draft.fields[2].length == 0 && m.State().draft.fields[2].data[0] == 0);
}

void TestDevice()
{
    Memory m;
    m.sh.LockScreen(m.now);
    CHECK(m.sh.SubmitLockPin("1234", m.now) == PinAttemptOutcome::WrongPin);
    m.failSettings = true;
    m.sh.ConfigurePins("5500", {});
    CHECK(!m.sh.Security().pins.configured);
    m.failSettings = false;
    m.sh.ConfigurePins("7346", "8833");
    CHECK(m.saved.pins.configured && m.saved.unlockPin.empty() && m.saved.panicPin.empty());
    CHECK(m.sh.SubmitLockPin("7346", m.now) == PinAttemptOutcome::Unlocked);
    m.sh.Tick(m.now + 60000);
    CHECK(m.sh.IsLocked());
    CHECK(m.sh.SubmitLockPin("9119", m.now + 60000) == PinAttemptOutcome::WrongPin);
    CHECK(m.sh.SubmitLockPin("8833", m.now + 60000) == PinAttemptOutcome::PanicTriggered);
}
} // namespace

int main()
{
    Memory offline;
    offline.Submit("4682");
    offline.Submit("4682");
    CHECK(!offline.writes && offline.State().mode == Mode::Blocked);
    std::uint32_t word = 1;
    const sec::CryptoHardwareBackend mock{nullptr, nullptr,
                                          [](void* ctx, std::uint32_t* out) noexcept
                                          {
                                              *out = ++*static_cast<std::uint32_t*>(ctx);
                                              return true;
                                          },
                                          &word};
    sec::RegisterCryptoBackend(&mock);
    TestSetup();
    TestFiles();
    TestEntries();
    TestPolicy();
    TestCapacity();
    TestDevice();
    sec::RegisterCryptoBackend(nullptr);
}
