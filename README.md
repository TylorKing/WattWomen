# BLE Wattmeter Scope

A native Windows data logger for Atorch wattmeters that report over Bluetooth Low Energy.
Live charts, chainable filters, notes on the chart, saved sessions, and an MCP server so
AI assistants can read the meter. No browser, no installer, no runtime.

![Dragging channels between charts, then building a filter chain](images/demo.gif)

*The animation and screenshots show made-up sample data.*

## Download

Get the programs from [Releases](../../releases):

| File | What it is |
|---|---|
| `UsbMeter.exe` | The app |
| `UsbMeterMcp.exe` | The MCP server, only needed for AI assistants |

The programs are not code-signed, so Windows SmartScreen may warn you on first start.

## Requirements

- Windows 10 or 11 with a Bluetooth LE adapter (built and tested on Windows 11)
- An Atorch meter. Tested with the **B50** and **T3**. Others such as J7-C, UD18 and DL24 should
  work but are untested.

## Getting started

1. Power the meter and close other apps connected to it (such as E-test on a phone).
2. Start `UsbMeter.exe` and press **Connect**.
3. Pick the meter in the list and press **Connect**. No Windows pairing is needed.
4. If no values appear, press a button on the meter.

A B50 is listed as **B50_BLE**. The **B50_SPP** that Windows shows in its own settings
is the classic serial side of the meter; do not pair it. If connecting fails with
*device unreachable*, try again.

No meter at hand? `UsbMeter.exe --demo` runs a simulated one.

## Charts

![Dragging a channel onto a chart](images/drag.png)

- Each channel shows its latest value with mean, minimum and maximum over the visible
  window, a selection or the whole log.
- **Drag a channel onto a chart** to show it there. A chart can hold several channels,
  and a channel can be on several charts.
- Drop it on **new chart** to open another one (five at most), or on **remove** to take
  it away.
- Drag across a chart to select a range and get its duration, charge and energy.

### Time bases and scrolling

![One chart with its own 5 minute time base](images/timebase.png)

- One time base applies to all charts, and each chart can have its own.
- The mouse wheel scrolls in time, `Ctrl` and the wheel zooms.
- The timeline below the charts shows the whole log and where each chart is.
- **Sync charts** keeps the shorter time window inside the longer one.

## Filters

![The filter panel with two filters in a chain](images/filters.png)

Chain up to four filters, for all charts or for a single one. They change only the
drawn lines. Live values, statistics, CSV and saved logs keep the readings as they
came from the meter.

| Filter | What it does |
|---|---|
| Spike removal | Replaces readings that stand far out from the median around them |
| Moving average | Plain mean over a window, trailing or centred |
| Exponential | Newer readings weigh more |
| Savitzky-Golay | Fits a curve around each reading and keeps peaks better |
| Low-pass FIR | Windowed-sinc filter for ripple |
| Low-pass FFT | The same job by FFT on overlapping blocks |
| Kalman | Follows the value through noise, tuned automatically or by hand |

The panel also shows what the filters took away and how the chain reacts to a sudden
load step.

## Notes, saving and export

- Double-click a chart to write a note. Select a range and press **Add section** to
  name it.
- **File > Save** writes one `.umlog` file with the readings, notes, sections, chart
  layout and filters. It opens again without a meter.
- Export CSV of the selection, the visible window or the whole log, save the charts as
  PNG, or copy the statistics.

![Dark colours with a selection](images/dark.png)

Dark colours are in the window's menu (click the icon in the title bar).

## Keyboard

| Key | Action |
|---|---|
| `Ctrl+D`, `Ctrl+P` | Connect, pause |
| `Ctrl+O`, `Ctrl+S` | Open, save |
| `N`, `S` | Write a note, name the selection as a section |
| `1` to `6` | Time base |
| `F` | Filter panel |
| `Y` | Sync charts on or off |
| Arrows, `+`, `-`, `L` | Scroll, zoom, return to the newest readings |

## Using it from an AI (MCP)

`UsbMeterMcp.exe` is a [Model Context Protocol](https://modelcontextprotocol.io) server.
It talks over standard input and output, opens no network port and writes nothing to
the meter. For Claude Code:

```powershell
claude mcp add --scope user usb-meter "C:\path\to\UsbMeterMcp.exe"
```

Other clients take the same program in their configuration. Add `--demo` for a
simulated meter.

It can find and connect to a meter, report statistics and a time series, mark moments
and save the recording. It also reads saved `.umlog` files. Ask it, for example,
*"Measure the power draw for 30 seconds."*

The meter takes one connection at a time, so disconnect it in the app first. Device
names and note texts reach the AI as quoted data, but do not open a stranger's log with
an AI that may act on your computer without asking.

## Good to know

- **Meter controls** can reset the meter's own counters. Sending commands has not been
  tried on real hardware yet.
- Unsaved readings are gone if the app or the PC stops.

## Building

Needs Visual Studio or the Build Tools with the **Desktop development with C++**
workload.

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1
```

The programs land in `build\bin`.


No licence has been chosen for this project yet.

Independent project, not affiliated with or endorsed by any meter manufacturer.
