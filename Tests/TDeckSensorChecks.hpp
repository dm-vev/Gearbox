// Raw GPIO and touch state transitions, without MMIO.
#pragma once

void TestSensorPolish() noexcept
{
    InputTDeck in;
    in.Init();
    in.SampleTrackball(2U | 8U, false, 0U);
    in.SampleTrackball(2U, false, 1U);
    in.SampleTrackball(8U, false, 3U);
    in.SampleTrackball(8U, false, 4U);
    auto e = in.PollTrackball();
    Expect(e.key == BootInputKey::Down && e.pressed, "Simultaneous axes resolve once");
    Expect(!in.PollTrackball().pressed, "Directional release");
    e = in.PollTrackball();
    Expect(e.key == BootInputKey::Right && e.timestampMs == 4,
           "Immediate axis change after blanking");
    (void)in.PollTrackball();
    in.SampleTrackball(0, true, 10);
    in.SampleTrackball(0, false, 11);
    in.SampleTrackball(0, true, 15);
    in.SampleTrackball(0, true, 34);
    Expect(in.PollTrackball().key == BootInputKey::None, "Click bounce discarded");
    in.SampleTrackball(0, true, 35);
    Expect(in.PollTrackball().pressed, "Stable click accepted");
    for (unsigned i = 0; i < InputTDeck::kTrackballQueueCapacity; ++i)
        Expect(in.InjectTrackballEdge(BootInputKey::Down, true, 50U + i), "Fill queue");
    in.SampleTrackball(0, false, 70);
    in.SampleTrackball(0, false, 90);
    (void)in.PollTrackball();
    in.SampleTrackball(0, false, 91);
    for (unsigned i = 0; i < 32U; ++i)
        e = in.PollTrackball();
    Expect(e.key == BootInputKey::Click && !e.pressed, "Release retried after full queue");
    in.SetHostBacklightAck(false);
    in.SyncKeyboardBacklight(100U, 100U);
    Expect(in.KeyboardBacklightLevel() == 0U && in.I2cClockKhz() == 200U, "LED NACK fallback");
    in.SetHostBacklightAck(true);
    in.SyncKeyboardBacklight(100U, 149U);
    Expect(in.KeyboardBacklightLevel() == 0U, "Backlight retry bounded");
    in.SyncKeyboardBacklight(100U, 150U);
    Expect(in.KeyboardBacklightLevel() == 100U, "LED cache updated on ACK");
}

void TestTouchFrames() noexcept
{
    TouchGt911 touch;
    TouchRawSample out{};
    const u8 point[]{10, 0, 30, 0};
    auto feed = [&](u8 status, u32 ms) { return touch.ConsumeFrame(status, point, ms, out); };
    Expect(feed(0x81, 100) && out.began, "GT911 press");
    Expect(!feed(0, 250) && !feed(0, 520), "Silence does not release held finger");
    Expect(!feed(0x80, 530) && feed(0x81, 546) && !out.began, "One zero frame filtered");
    Expect(!feed(0x80, 570) && feed(0, 586) && !out.touched && !out.cancelled &&
               out.timestampMs == 570 && out.x == 30 && out.y == 229,
           "Confirmed lift keeps original time and position");
    Expect(!feed(0x80, 590), "Exactly one release");
    Expect(feed(0x81, 600) && feed(0, 1400) && out.cancelled, "Missing lift cancels without tap");
    Expect(feed(0x81, 1500) && feed(0x82, 1520) && out.cancelled && !feed(0x81, 1540) &&
               !feed(0x80, 1560) && feed(0x81, 1610) && out.began,
           "Reject multiple contacts until lift");
}
