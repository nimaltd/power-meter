# Changelog

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [2.0.0] - 2026-12-26

Written anew. The library is called `pm` now, for its functions and files, and the
repository is still power-meter. The [README](README.md) lists every old call with
its new one, under "Coming from version 1".

### Changed

- **The DMA goes round by itself**, and `pm_read_nb()` takes the samples out of it on
  every pass of the loop. There is no callback to forward and nothing in an interrupt.
- **A handle for each meter**, set up by `pm_init()`. The one global `pmeter` and
  `pmeterConfig.h` are gone, so three phases are three handles.
- **Whole numbers only**: mV, mA, mW and Wh. It brings in no floating point code, and
  a load of 5 W counts the same after a year as on the first day.
- 4000 samples a second of each, 80 in a cycle at 50 Hz. It was 1000, or 20.
- One result a second, over whole cycles of the mains, whatever the frequency.
- 2 KB of RAM in place of 8 KB.
- Two steps of calibration in place of four, `pm_zero()` with no load and
  `pm_calibrate()` with a heater on. They need no second voltage or current.
- `pm_read()` waits through osal, so with an RTOS the other threads run.
- **What the handle holds is in groups**: the measured values in `data`, so
  `meter.data.voltage`, the calibration in `cal`, and what the library keeps for
  itself in `priv`.
- The licence is Apache 2.0. It was GPL.

### Added

- The mains frequency, to 0.01 Hz.
- **The angle between the two sensors is calibrated away.** A current transformer is a
  few degrees off, and 4 degrees are 12 % of the power of a motor. One clamped on
  backwards comes right by the same.
- The power has a sign, so what a solar inverter gives back is counted back.
- What the voltage leaks into the current's channel is measured by `pm_zero()` and
  taken off.
- Errors: a loop that came too late, an ADC that gives nothing, and the HAL's own.
  An ADC that stopped is started again.
- Host unit tests, run on every commit, and `libnima.yml`, for
  [libNIMA](https://github.com/nimaltd/libNIMA).

### Fixed

- **The reactive power was wrong**: the angle in degrees went into `sinf()`, which
  takes radians.
- **Energy stopped adding up.** `wh` was a `float`, and at 100 kWh a load under 14 W
  was less than its last digit.
- **Samples were lost without a word** when the loop was late by a buffer, and the
  energy with them.
- Every buffer counted as one second, whatever the timer's clock made of it.
- Currents under 5 counts were taken for noise and left out of every cycle, also from
  a large current near its zero crossings.
- `pmeter_calib_load()` was in the header and nowhere else, so it did not link.

## [1.2.1] - 2021-03-21

- Added `pmeter_pause()`, `pmeter_resume()` and `pmeter_set_counter()`.

## [1.2.0] - 2021-03-06

- Calibration at two points.

## [1.0.0] - 2021-01-16

- First release.
