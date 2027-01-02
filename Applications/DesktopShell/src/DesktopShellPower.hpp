// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
// Layer: Applications. Live battery telemetry formatting for the System tab.
#pragma once
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Foundation/Format.hpp"
namespace gbx::apps::desktop_shell::views
{
[[nodiscard]] inline std::string_view BatteryText(const DesktopShell& shell,
                                                  std::span<char> buf) noexcept
{
    const auto& t = shell.PowerTelemetry();
    foundation::BufferWriter battery{buf};
    if (shell.BatteryKnown() && t.batteryMv)
    {
        battery.write_u64(t.batteryMv).write(" mV · ").write_u64(shell.BatteryPercent()).write("%");
        if (shell.IsCharging())
            battery.write(" · Charging");
        else if (shell.BatteryCritical())
            battery.write(" · Critical");
        else if (shell.StatusBar().m_lowWarning)
            battery.write(" · Low");
        else if (t.usbPresent)
            battery.write(" · USB");
        else if (t.remainingHoursTenths)
            battery.write(" (~").write_u64(t.remainingHoursTenths / 10U).write("h)");
    }
    return battery.view();
}
} // namespace gbx::apps::desktop_shell::views
