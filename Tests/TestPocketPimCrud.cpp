// Gearbox6 OS — model, open files and checkpoint compatibility.
#include "PocketPimPort.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace
{
using namespace gbx::test::pim;
using namespace gbx::apps::pocket_pim;
using Codec = PimFormatCodec;

void Checkpoint(const Model& model) noexcept
{
    std::array<std::uint8_t, 2048> buffer{};
    const auto size = model.SaveCheckpoint(buffer);
    assert(size);
    Model copy{};
    const auto bytes = std::span{buffer}.first(*size);
    assert(copy.RestoreCheckpoint(bytes).is_ok());
    assert(copy.GetEventAt(0)->category == "Travel");
    assert(copy.GetEventAt(0)->notes == "Board at 6");
    assert(copy.GetContactAt(0)->email == "a@example.org");
    assert(copy.GetContactAt(0)->notes == "West");
    assert(copy.GetTaskAt(0)->completed && copy.GetTaskAt(0)->body == "Bring ID");
    assert(copy.GetNoteAt(0)->body == "Updated");
    buffer[*size - 1] ^= 1;
    assert(!copy.RestoreCheckpoint(bytes).is_ok());
    assert(copy.GetEventAt(0)->category == "Travel");

    std::array<std::uint8_t, 256> payload{};
    gbx::foundation::BinaryWriter w{payload};
    assert(w.WriteU32(2).is_ok() && w.WriteU8(1).is_ok());
    for (int i = 0; i < 3; ++i)
    {
        assert(w.WriteU8(0).is_ok());
    }
    assert(w.WriteU32(1).is_ok() && w.WriteLengthPrefixedString("Legacy").is_ok());
    assert(w.WriteLengthPrefixedString("@old").is_ok() &&
           w.WriteLengthPrefixedString("123").is_ok());
    const auto old = gbx::foundation::CheckpointEnvelope::Seal(
        Model::kCheckpointMagic, 1, std::span{payload}.first(w.BytesWritten()), buffer);
    assert(old && copy.RestoreCheckpoint(std::span{buffer}.first(*old)).is_ok());
    assert(copy.GetContactAt(0)->name == "Legacy" && copy.GetContactAt(0)->email.empty());
    assert(!copy.GetEventCount() && !copy.GetTaskCount());
}

void ModelEdits() noexcept
{
    Model m{};
    const auto contact = m.AddContact("Alice", "@a", "123");
    const auto note = m.AddNote("Reminders", "Body", 20270101);
    const auto task = m.AddTask("Pack", 1, 0);
    const auto event = m.AddEvent(20270102, 420, 35, "Ferry");
    assert(contact && note && task && event);
    auto c = *m.GetContactAt(0);
    assert(c.email.assign("a@example.org") && c.notes.assign("West"));
    assert(m.UpdateContact(c).is_ok() && m.GetContactAt(0)->id == *contact);
    assert(m.UpdateNote(*note, "Checklist", "Updated", 20270102).is_ok());
    auto t = *m.GetTaskAt(0);
    t.completed = true;
    assert(t.body.assign("Bring ID") && m.UpdateTask(t).is_ok() && m.GetTaskAt(0)->id == *task);
    auto e = *m.GetEventAt(0);
    e.dayKey = 20280229;
    assert(e.category.assign("Travel") && e.notes.assign("Board at 6"));
    assert(m.UpdateEvent(e).is_ok() && m.GetEventAt(0)->id == *event);
    e.dayKey = 20270229;
    assert(!m.UpdateEvent(e).is_ok() && m.GetEventAt(0)->dayKey == 20280229);
    assert(!m.AddEvent(20271201, 1440, 30, "Bad") && !m.AddEvent(20271201, 0, 0, "Bad"));
    assert(!m.AddContact("  ", "", "") && !m.AddTask("T", 4, 0));
    assert(!m.UpdateNote(*note, "01234567890123456789012345678901", "Lost", 0).is_ok());
    std::array<SearchHit, 5> hits{};
    assert(m.SearchAll("Bring", hits) == 1 && hits[0].id == *task);
    assert(!m.AddNote("NUL", Text{"a\0b", 3}, 0));
    assert(!m.AddContact("Bad", "", "", Text{"\xFF", 1}));
    Checkpoint(m);
    assert(m.DeleteEvent(*event).is_ok() && !m.UpdateEvent(e).is_ok());
    assert(m.DeleteContact(*contact).is_ok() && !m.UpdateContact(c).is_ok());
    assert(m.DeleteNote(*note).is_ok() && !m.UpdateNote(*note, "X", "", 0).is_ok());
    assert(m.DeleteTask(*task).is_ok() && !m.UpdateTask(t).is_ok());
}

void RoundTrip() noexcept
{
    Model before{}, after{};
    constexpr Text body = "  first\n\n---\n@day=42\nпоследняя \t\n";
    constexpr Text line = "  End;\\, Start\nNext";
    assert(before.AddContact("Lee, Ava", "@ava", "+123", "ava@example.com", line, "node", "Work"));
    assert(before.AddContact("Алексей", "", ""));
    assert(before.AddNote("Now", body, 20280102));
    const auto task = before.AddTask("Check", 2, 20280229, body);
    assert(task && before.SetTaskCompleted(*task, true).is_ok());
    assert(before.AddEvent(20280229, 1439, 2, "Late; shift", "A,B", line));
    Port port{};
    std::array<char, Sync::kFileBufferBytes> scratch{};
    assert(Sync::SaveAll(before, port, scratch).is_ok());
    const auto cards = port.cards.data.view();
    assert(cards.starts_with("BEGIN:VCARD\r\nVERSION:3.0\r\nN:Lee\\, Ava;;;;\r\n"));
    assert(cards.find("FN:Lee\\, Ava\r\n") != Text::npos);
    assert(cards.find("EMAIL:ava@example.com\r\n") != Text::npos);
    assert(cards.find("NOTE:  End\\;\\\\\\, Start\\nNext\r\n") != Text::npos);
    port.Load(after);
    port.Load(after);
    assert(after.GetContactCount() == 2 && after.GetContactAt(1)->name == "Алексей");
    assert(after.GetContactAt(0)->mesh == "node" && after.GetContactAt(0)->group == "Work");
    assert(after.GetContactAt(0)->notes == line && after.GetNoteAt(0)->body == body);
    assert(after.GetTaskAt(0)->completed && after.GetTaskAt(0)->body == body);
    assert(after.GetEventAt(0)->category == "A,B" && after.GetEventAt(0)->notes == line);
    assert(after.GetEventAt(0)->title == "Late; shift");
    assert(Sync::ExportVCard(after, port, scratch).is_ok());
    assert(port.cards.writes == 2 && port.notes.writes == 1 && port.calendar.writes == 1 &&
           port.tasks.writes == 1);
    port.failWrite = true;
    assert(!Sync::ExportVCard(after, port, scratch).is_ok());
    assert(port.cards.writes == 2);
    port.failWrite = false;
    assert(!Sync::LoadAll(after, port, std::span{scratch}.first(16)).is_ok());
    assert(!after.GetContactCount());
    assert(!Sync::SaveAll(before, port, std::span{scratch}.first(16)).is_ok());
    assert(port.cards.writes == 2);
}

void LegacyFiles() noexcept
{
    Model m{};
    assert(Codec::ParseVCard("BEGIN:VCARD\nVERSION:3.0\nFN:Pat\nNICKNAME:p\nTEL:1\nEND:VCARD\n", m)
               .is_ok());
    assert(Codec::ParseNotesMarkdown("# Old\n@day=2\nOriginal\n---\n", m).is_ok());
    assert(Codec::ParseTasksTxt("[x] P1 20270102 Call Pat\n", m).is_ok());
    assert(Codec::ParseICal("BEGIN:VEVENT\nDAY:5\nMIN:600\nDUR:30\nSUMMARY:Meet\nEND:VEVENT\n", m)
               .is_ok());
    assert(m.GetContactAt(0)->phone == "1" && m.GetNoteAt(0)->body == "Original");
    assert(m.GetTaskAt(0)->completed && m.GetEventAt(0)->startMinute == 600);
    assert(!Codec::ParseVCard("BEGIN:VCARD\nFN:Lost\n", m).is_ok());
    assert(!Codec::ParseICal("BEGIN:VCALENDAR\n", m).is_ok());
    assert(!Codec::ParseICal("BEGIN:VEVENT\nDAY:1\nMIN:65536\nDUR:3\nSUMMARY:Bad\nEND:VEVENT\n", m)
                .is_ok());
    assert(!Codec::ParseNotesMarkdown("# Partial\n@day=2\nBody", m).is_ok());
    assert(!Codec::ParseTasksTxt("[ ] P9 0 Gone\n", m).is_ok());
}

void FullCollections() noexcept
{
    std::array<char, 191> worst{};
    worst.fill(',');
    const Text value{worst.data(), worst.size()};
    Model m{};
    for (unsigned i = 0; i < 24; ++i)
    {
        assert(m.AddContact(value.substr(0, 31), value.substr(0, 31), value.substr(0, 23),
                            value.substr(0, 63), value.substr(0, 95), value.substr(0, 31),
                            value.substr(0, 31)));
        assert(m.AddEvent(20270102, 540, 30, value.substr(0, 39), value.substr(0, 23),
                          value.substr(0, 95)));
        assert(m.AddTask(value.substr(0, 47), 1, 20270102, value));
        if (i < 16)
        {
            assert(m.AddNote(value.substr(0, 31), value, 20270102));
        }
    }
    assert(!m.AddContact("Full", "", "") && !m.AddNote("Full", "", 0));
    assert(!m.AddEvent(20270102, 0, 1, "Full") && !m.AddTask("Full", 1, 0));
    Port port{};
    std::array<char, Sync::kFileBufferBytes> out{};
    assert(Sync::SaveAll(m, port, out).is_ok());
    assert(port.calendar.data.size() < Sync::kCalendarBufferBytes);
    assert(port.notes.data.size() < Sync::kNotesBufferBytes);
    assert(port.cards.data.view().find("\r\n ") != Text::npos);
    port.Load(m);
    assert(m.GetContactCount() == 24 && m.GetEventCount() == 24 && m.GetNoteCount() == 16);
    assert(m.GetContactAt(23)->notes == value.substr(0, 95));
    assert(m.GetTaskAt(23)->body == value);
}
} // namespace

int main()
{
    ModelEdits();
    RoundTrip();
    LegacyFiles();
    FullCollections();
}
