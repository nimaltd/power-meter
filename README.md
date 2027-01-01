# ⚡ power-meter

[![CI](https://github.com/nimaltd/power-meter/actions/workflows/ci.yml/badge.svg)](https://github.com/nimaltd/power-meter/actions/workflows/ci.yml)
[![Stars](https://img.shields.io/github/stars/nimaltd/power-meter?style=social)](https://github.com/nimaltd/power-meter)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE.md)

A mains power meter on the ADC of an STM32, written in C for the STM32 HAL.

A voltage sensor, a current sensor, two ADC pins and a timer. Once a second it gives the voltage, the current, the active, reactive and apparent power, the power factor and the frequency, and it adds up the energy. It works on any STM32 family, bare metal or with FreeRTOS or ThreadX.

In code it is called `pm`: `pm_init()`, `pm_read()`, `PM_ERR_NONE`.

> **Mains voltage kills.** Nothing of the mains may touch the MCU or its ground. The voltage comes through a transformer or an isolated sensor, and the current through a current transformer clamped around an insulated wire. If you are not sure how to do that, leave that side to somebody who is. This is not a certified meter: do not bill with it, and do not let safety hang on it.

---

## ✨ What you get

- mV, mA, mW, mVA, mVAR, power factor and frequency, new every second, and Wh, VAh and VARh
- `pm_read_nb()` on every pass of your main loop. The timer and the DMA sample by
  themselves, 4000 times a second, and there is no interrupt code to write
- Calibrated in two steps, once: nothing switched on, then a heater
- The error in angle of a current transformer is calibrated away with the rest, and one
  clamped on backwards too
- Power has a sign: a solar inverter counts back
- Distorted currents, of dimmers and power supplies, come out right, as every sample counts
- Energy never stops adding up, however small the load and however much was counted
- Whole numbers only: no floating point anywhere
- Lost samples and a stopped ADC are errors, and it goes on by itself after them
- No configuration file
- Small: about 4.5 KB of flash on a Cortex-M4, 6 KB on an M0, and 2 KB of RAM for each meter
- Unit tested on every commit, on mains and loads of the tests' own

---

## 📁 Layout

```
src/    pm.h, pm.c, pm_version.h
test/   host unit tests, run on a PC
```

Installed into a project, the code keeps its `src/` folder, with the README, changelog and licence files around it. There is no `test/`: the section below about the tests refers to this repository, not to an installed copy.

`pm_version.h` is for code that needs to know the version: `#if PM_VERSION >= PM_VERSION_OF(2, 0, 0)`, or `PM_VERSION_STRING` to print it.

---

## ⚙️ Installing it

[libNIMA](https://github.com/nimaltd/libNIMA) copies the library into your project and adds it to your CMake, STM32CubeIDE, Keil, IAR or Makefile project for you. Your project file is backed up first.

Get it once per machine from [its releases page](https://github.com/nimaltd/libNIMA/releases/latest): the installer for Windows, macOS or Linux, which puts the `libnima` command on your PATH as well.

Then, from the root of your STM32 project:

```bash
libnima nimaltd/power-meter
```

pm waits through [osal](https://github.com/nimaltd/osal), so libNIMA puts that in first, and asks for its folder like any library. If it is in your project already, it is kept, and nothing is asked.

### From a downloaded zip

Downloaded this repository with **Code**, **Download ZIP**? Give libNIMA the zip in place of `nimaltd/power-meter`, with no need to unpack it:

```bash
libnima D:/Downloads/power-meter-main.zip
```

Only the files the library needs are copied into your project, and the zip is left alone. An unpacked folder works the same way. On a machine with no internet, give it osal's as well, so it does not try to fetch it: `libnima D:/Downloads/power-meter-main.zip D:/Downloads/osal-main.zip`. [libNIMA's README](https://github.com/nimaltd/libNIMA#using-it) has every option, and how to install on a machine with no internet at all.

### Updating, and pinning a version

Run the same command again, and the code is replaced. osal is updated only when pm needs a newer one, and your setting in `osal_config.h` is kept.

By default you get the newest code on `main`. To hold a project on one version, add `--ref` with a commit:

```bash
libnima nimaltd/power-meter --ref fece8b9
```

### Or copy the files in by hand

1. Copy `src/pm.h` and `src/pm_version.h` into your project's `Core/Inc`
2. Copy `src/pm.c` into your project's `Core/Src`
3. Copy every header in the `src` folder of [osal](https://github.com/nimaltd/osal) into `Core/Inc`

### Or add the whole repository to a CMake build

If you keep this repository as a submodule rather than installing it:

```cmake
add_subdirectory(osal)     # pm needs it, and links it for you
add_subdirectory(power-meter)
target_link_libraries(${CMAKE_PROJECT_NAME} nimaltd::pm)
```

`target_link_libraries` has no `PRIVATE` on purpose. CubeMX links your application without one, and CMake refuses to mix the two forms on one target. The RTOS setting comes from `osal/src/osal_config.h`, beside `osal.h`.

The target is INTERFACE, the same kind `libnima` writes: the sources compile as part of your own target, so they find `main.h` and the HAL with your include paths and defines.

---

## 🔌 Wiring and CubeMX

Both sensors give a small AC voltage, and the ADC takes only 0 to 3.3 V. So both sit on half of the supply:

```
    VDDA ---[10k]---+---[10k]--- GND
                    |
                    +---||--- GND             10 uF
                    |
         +----------+----------+
         |                     |
    [ voltage sensor ]    [ current transformer ]
    [ 1 V rms        ]    [ with its burden     ]
         |                     |
       [1k]                  [1k]
         |                     |
         +---||--- GND         +---||--- GND  100 nF each
         |                     |
      ADC, first            ADC, second
```

- **Voltage**: a small transformer, 230 V to 9 V, and a divider to about 1 V rms. Or a module such as the ZMPT101B
- **Current**: a current transformer, such as the SCT-013-000, 100 A to 50 mA, with a burden of 22 ohm across it. Clamp it around **one** wire, the live one: around the whole cable the two currents cancel out. Never leave one on a live wire without its burden, or it makes a high voltage
- At the highest voltage and current you expect, the peaks have to stay within 0 and 3.3 V: 1.1 V rms at the pin at the most
- The two 1k and 100 nF should be alike. They take the edge off what is too fast for 4000 samples a second

In CubeMX, for the **ADC**:

1. Two channels, **Number Of Conversion** 2: Rank 1 the voltage, Rank 2 the current. An F0 or an L0 has no ranks and goes by the channel numbers, and so does a G0 or C0 with its sequencer on **not fully configurable**: there the voltage takes the lower one
2. **Scan Conversion Mode** Enabled, **Continuous Conversion Mode** Disabled
3. **External Trigger Conversion Source**: Timer x Trigger Out event, on the rising edge. On an F1 that is TIM3
4. **DMA Settings**: **Add** the ADC. Mode **Circular**, Direction **Peripheral To Memory**, **Increment Address** for the memory only, Data Width **Half Word** for both
5. **DMA Continuous Requests** Enabled, where the page has it. An H7 has **Conversion Data Management Mode** in its place: DMA Circular Mode
6. The same **Sampling Time** for both, not the shortest

On an H5, H7RS, N6, U3, U5 or WBA, which have a GPDMA, step 4 is a channel with the ADC's request, **Circular Mode** on, source and destination **Half Word**, and only the destination address incremented. CubeMX starts with Byte for both and with no increment: change them.

For the **timer** of step 3: **Clock Source** Internal Clock. Everything else `pm_init()` sets. The timer and the ADC are the meter's alone.

The time comes from the MCU's clock, and so do the frequency and the energy. With a crystal they are right to a few thousandths of a percent. The internal oscillator may be 1 % off.

On an F7 or H7 with the data cache on, the DMA and the CPU can see different copies of the memory. Keep the `pm_t` where the cache does not reach, or turn the cache off. On an H7, DMA1 and DMA2 cannot reach the DTCM RAM at `0x20000000`, so keep it in AXI SRAM at `0x24000000` or higher.

---

## 🚀 Getting started

This is the whole program:

```c
#include "pm.h"

pm_t meter;

int main(void)
{
    /* ... HAL init, MX_DMA_Init(), MX_ADC1_Init(), MX_TIM3_Init() ... */

    /* 84 is the timer's clock in MHz. */
    pm_init(&meter, &hadc1, &htim3, 84);

    while (1)
    {
        if (pm_read_nb(&meter) == PM_ERR_NONE)
        {
            /* Once a second. */
            show(meter.data.voltage, meter.data.current, meter.data.power, meter.data.wh);
        }

        /* The rest of your program. */
    }
}
```

The timer's clock is **APB1 Timer clocks** or **APB2 Timer clocks** on CubeMX's Clock Configuration page, by the bus the timer is on. It has to be right: all of the time in the meter comes from it. `frequency` tells you: with 72 for a clock of 84, mains of 50 Hz read as 42.86, and further off as 0.

Every call returns `PM_ERR_NONE` when it worked, which is 0. So check for it by name: `if (pm_read_nb(...))` would mean "if it failed".

- `pm_read_nb()` returns at once, with `PM_ERR_BUSY` until a second is over. The first result takes two, as the first second only finds where 0 V is
- Come back at least every **100 ms**. The samples wait in the DMA's ring that long. Later than that some are lost: the call returns `PM_ERR_LATE` once, a new second starts, and `late` counts it. The energy of the lost time is not counted
- `pm_read()` waits for the next second and returns it, for a program with nothing else to do, or a thread of its own

Before calibration `voltage` and `current` are in ADC counts, rms.

### Calibrating

Once, with another meter to compare with and a resistive load: a heater, a kettle, or an old light bulb. The larger the better.

```c
/* The mains on, and nothing switched on behind the current sensor. */
pm_read(&meter);
pm_zero(&meter);

/* Switch the heater on, wait for a key, and read the other meter. */
pm_read(&meter);
pm_calibrate(&meter, 231400, 8650);     /* 231.4 V and 8.65 A */

save(&meter.cal, sizeof(meter.cal));
```

- After more than 100 ms without a call, `pm_read()` starts a new second. So the one it returns has the load in it from beginning to end
- `pm_zero()` finds the noise, and what the voltage leaks into the current's channel over the board. Without it a meter with nothing on shows a few watts
- `pm_calibrate()` finds the size of both, and the angle between them. A heater's current is in step with the voltage, so whatever angle is there comes from the sensors. An SCT-013 is about 4 degrees off, which would make 12 % of the power of a motor
- A load that is more than 30 degrees off is no resistor, and under 8 counts of voltage or current there is too much noise in it. Both are `PM_ERR_INVALID`, and nothing is changed

On the next start, put it back after `pm_init()`:

```c
pm_init(&meter, &hadc1, &htim3, 84);
load(&meter.cal, sizeof(meter.cal));
```

With no other meter at hand, set it from the parts. For 12 bits at 3.3 V, 1000 counts are 805.7 mV at the pin:

```c
/* 230 V make 1 V at the pin: 805.7 mV are 185.3 V. */
meter.cal.v_raw = 1000 * 256;
meter.cal.v_mv  = 185303;

/* 100 A make 50 mA, over 22 ohm 1.1 V: 805.7 mV are 73.2 A. */
meter.cal.i_raw = 1000 * 256;
meter.cal.i_ma  = 73242;
```

That is as good as the parts are, a few percent, and leaves the angle in.

### Energy

`meter.data.wh`, `.vah` and `.varh` go on counting from what they hold. They are yours to set: 0 to start over, or what you saved before the power went. What is less than a whole one is kept apart and not lost.

Do not write them to flash every second: at 10 000 erases a page lasts three hours. Every quarter of an hour, or when the supply goes down, is better.

### Three phases, or several meters

A `pm_t`, an ADC and a timer for each. The sum of their `power` is the power of all.

### With an RTOS

Set `OSAL_RTOS` in your `osal_config.h`:

| Value | For |
|---|---|
| `OSAL_RTOS_NONE` | Bare metal, no RTOS |
| `OSAL_RTOS_CMSIS_V1` | FreeRTOS through CMSIS-RTOS v1, `cmsis_os.h` |
| `OSAL_RTOS_CMSIS_V2` | FreeRTOS through CMSIS-RTOS v2, `cmsis_os2.h` |
| `OSAL_RTOS_THREADX` | ThreadX, `tx_api.h` |

`pm_read()` then sleeps a tick at a time, and your other threads run. Give the meter a thread of its own that does little else:

```c
void meter_thread(void *argument)
{
    pm_init(&meter, &hadc1, &htim3, 84);

    for (;;)
    {
        if (pm_read(&meter) == PM_ERR_NONE)
        {
            /* Hand the results on, and be back within 100 ms. */
        }
    }
}
```

Start the RTOS first, and use a handle from one thread only.

---

## 🧰 API

| Function | What it does |
|---|---|
| `pm_err_t pm_init(pm_t *handle, ADC_HandleTypeDef *hadc, TIM_HandleTypeDef *htim, uint16_t mhz)` | Set up a meter, and start measuring |
| `pm_err_t pm_read(pm_t *handle)` | Wait for the next second to be measured |
| `pm_err_t pm_read_nb(pm_t *handle)` | The same without waiting: `PM_ERR_BUSY` until a second is over. On every pass of the loop, at least every 100 ms |
| `pm_err_t pm_zero(pm_t *handle)` | Take the last second as one with no load |
| `pm_err_t pm_calibrate(pm_t *handle, uint32_t voltage_mv, uint32_t current_ma)` | Take the last second as one with this voltage and current, through a resistive load |

What a `pm_t` holds for you to read, or set:

| Member | Is |
|---|---|
| `data.voltage`, `data.current` | mV and mA, rms |
| `data.power` | Active power in mW. Below 0 it flows back |
| `data.reactive` | Reactive power of the fundamental in mVAR. Above 0 for a motor, below 0 for a capacitor |
| `data.apparent` | Voltage times current, in mVA |
| `data.pf` | `power` over `apparent` in thousandths, with the sign of `power` |
| `data.frequency` | Hundredths of a Hz: 4998 is 49.98. 0 when there is no mains, or outside 40 to 70 Hz |
| `data.wh`, `data.vah`, `data.varh` | Energy. Yours to set, or to clear |
| `cal` | The calibration. Yours to save, and to put back |
| `data.late` | How often samples were lost, as the loop came back too late |
| `data.result` | How the last second ended, `PM_ERR_BUSY` before the first |

Up to 2 MW and 8 kA. Past that a value stays at the limit.

| Error | Means |
|---|---|
| `PM_ERR_NONE` | Done |
| `PM_ERR_INVALID` | From `pm_init()`: `mhz` of 0, or an ADC with no DMA, or one not set up as above: Circular, Peripheral To Memory, the memory incremented, Half Word for both. From a read: a handle that is not set up, or a `cal` of zeros, as from an EEPROM nobody wrote yet. From `pm_zero()` and `pm_calibrate()`: the last read did not work, no mains, or a load that will not do, as above |
| `PM_ERR_BUSY` | The second is not over: call `pm_read_nb()` again |
| `PM_ERR_HAL` | The HAL refused to start the ADC or the timer: one of them runs already, or was never set up |
| `PM_ERR_LATE` | `pm_read_nb()` came back over 100 ms late. Samples are lost, and a new second has started |
| `PM_ERR_NO_SAMPLES` | The ADC gave nothing for 100 ms. It has been started again |

After any error of a read, just go on calling. To stop for a while, `HAL_TIM_Base_Stop()` on the timer and `HAL_TIM_Base_Start()` again: meanwhile reads return `PM_ERR_NO_SAMPLES`.

No function may be called from an interrupt.

A `NULL` pointer is a bug in the calling code, so it is not returned as an error: `assert_param()` stops at it, the way the HAL does. That needs **Enable Full Assert** in CubeMX (Project Manager, Code Generator), which defines `USE_FULL_ASSERT`. Turn it on while developing, and a `NULL` lands in `assert_failed()` with the file and line. Without it, nothing checks.

---

## 🎯 How close it comes

In the tests, with an ADC of 12 bits and half a count of noise, a voltage sensor for 230 V and a current sensor for 100 A, against what the mains and the load were set to:

| What | Within |
|---|---|
| Voltage and current, 5 A and more, 45 to 65 Hz | 0.1 % |
| Active, reactive and apparent power, the same, at any angle | 0.1 % of the apparent |
| The same with a current sensor 4 degrees off, or on backwards | 0.1 % |
| All of them behind a dimmer at half | 0.5 % |
| Frequency | 0.01 Hz |
| 4.6 W, on the sensor for 23 kW | 0.7 W |

That is the arithmetic and the ADC. Your sensors come on top: a good current transformer is within 1 % from a tenth of its range up, and a cheap one within 3 %. A sensor for 100 A gives little for 1 A: for small loads take one for 5 or 20 A, or pass the wire through it several times, and give `pm_calibrate()` the current of the other meter as it is.

---

## 🧪 Running the tests

The tests run on your PC, not on hardware. The HAL and osal are replaced by fakes, and the mains are made up: a sine of any voltage and frequency, with harmonics, noise, motors, capacitors and a dimmer behind it, through sensors that are at an angle, backwards, or leak into each other. An ADC converts them at the pace of the timer pm set up, into a ring that goes round whether pm keeps up or not. Loops that are late, an ADC that stops, mains that go away and an EEPROM of zeros are in it too. You need cmake and any C compiler, nothing else: [Unity](https://github.com/ThrowTheSwitch/Unity) is vendored into `test/unity/`, so there is nothing to install.

One command does everything:

```bash
python test/run_tests.py
```

It configures, builds and runs the suite, once for each of the two kinds of DMA, then tells you plainly whether it passed. The RTOS is osal's, with its own tests. Add `--clean` to start from an empty build folder.

If you prefer doing it by hand:

```bash
cmake -S test -B test/build
cmake --build test/build
ctest --test-dir test/build --output-on-failure
```

---

## ⬆️ Coming from version 1

Version 1 is kept as the release [v1.2.1](https://github.com/nimaltd/power-meter/releases/tag/v1.2.1), for a project that stays on it.

In CubeMX, set the ADC's DMA from Normal to **Circular**, and DMA Continuous Requests to **Enabled**. The rest can stay.

| Was | Is now |
|---|---|
| `pmeter_init(mhz, calib)` | `pm_init(&meter, &hadc1, &htim15, mhz)`, then `meter.cal = ...` |
| `pmeter_callback()` in `HAL_ADC_ConvCpltCallback()` | Gone. Take it out |
| `pmeter_loop()`, 1 when new | `pm_read_nb(&meter) == PM_ERR_NONE` |
| `pmeter.v`, `.i`, `.w`, `.va`, `.var` as `float` | `meter.data.voltage`, `.current`, `.power`, `.apparent`, `.reactive`, in thousandths: mV, mA, mW, mVA, mVAR |
| `pmeter.pf`, `pmeter.fi` | `meter.data.pf` in thousandths. The sign of `reactive` says which way the angle goes |
| `pmeter.wh`, `.vah`, `.varh` | `meter.data.wh`, `.vah`, `.varh`, as whole numbers |
| `pmeter_reset_counter()`, `pmeter_set_counter()` | Write to `meter.data.wh`, `.vah` and `.varh` |
| `pmeter_pause()`, `pmeter_resume()` | `HAL_TIM_Base_Stop()`, `HAL_TIM_Base_Start()` |
| `pmeter_calib_step1_...` to `step4_...` | `pm_zero()` and `pm_calibrate()`. An old calibration does not fit: do it once again |
| `pmeterConfig.h`, `_PMETER_RTOS` | `OSAL_RTOS` in `osal_config.h`. The rest is gone |

Version 1 had faults your code may have worked around: `var` was wrong, small loads stopped counting once `wh` was large, and a late loop lost energy without a word. The [changelog](CHANGELOG.md) lists all that is fixed.

---

## 🛠️ Troubleshooting

**`PM_ERR_NO_SAMPLES` from the start.** The timer's trigger does not reach the ADC: check External Trigger Conversion Source, and that it names the timer you gave `pm_init()`. On an F7 or H7 it may be the memory the DMA cannot reach, as above.

**`PM_ERR_NO_SAMPLES` again and again, and never a result.** The DMA stops after one round. Turn DMA Continuous Requests on.

**`PM_ERR_INVALID` from `pm_init()`.** The ADC's DMA is on Normal, a Data Width is not Half Word, or the address in memory is not incremented. It has to be Circular, and Half Word for both. A GPDMA starts at Byte and with no increment.

**`frequency` is 0 with the mains there, or far from theirs.** The timer's clock is not the `mhz` you gave `pm_init()`, and the energy is wrong by as much.

**`voltage` and `current` are swapped.** So are the ranks. On an F0 or an L0, the voltage goes to the lower channel.

**`pm_calibrate()` returns `PM_ERR_INVALID`.** Look at `data.result`, `data.frequency`, `priv.raw_voltage` and `priv.raw_current` in the debugger, the last two at least 2048. If they are fine, the load is not a resistor. A vacuum cleaner or a fan heater on low will not do.

**The current is 0 with a load on.** The current transformer goes around the whole cable. It has to be one wire of it.

**The power is well below voltage times current.** With a motor, a dimmer or a power supply that is right, and `pf` says by how much. With a heater, calibrate again.

**A few watts with nothing on.** `pm_zero()`, with the mains on.

**The values jump.** The peaks may be cut off at 0 or 3.3 V: look at the pins with a scope. Or a loop that comes late, which `late` counts.

---

## 🤝 Contributing

Bug reports and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) for the style rules and how to run the tests. Nothing to sign, just open a pull request.

---

## 💖 Support

I write these libraries in my own time and give them away, because good tools should be easy to get. If this one saved you an afternoon, there are two things that genuinely help:

**⭐ Star the repo.** It costs you one click, it helps other engineers find the library, and it is the main reason I keep going.

**☕ [Buy me a coffee on Ko-fi](https://ko-fi.com/nimaltd).** Any amount is a real motivation to keep writing, documenting and maintaining this work.

[![GitHub](https://img.shields.io/badge/GitHub-Follow-black?style=for-the-badge&logo=github)](https://github.com/NimaLTD)
[![YouTube](https://img.shields.io/badge/YouTube-Subscribe-red?style=for-the-badge&logo=youtube)](https://youtube.com/@nimaltd)
[![Instagram](https://img.shields.io/badge/Instagram-Follow-purple?style=for-the-badge&logo=instagram)](https://instagram.com/github.nimaltd)
[![LinkedIn](https://img.shields.io/badge/LinkedIn-Connect-blue?style=for-the-badge&logo=linkedin)](https://linkedin.com/in/nimaltd)
[![Email](https://img.shields.io/badge/Email-Contact-red?style=for-the-badge&logo=gmail)](mailto:nima.askari@gmail.com)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-Support-orange?style=for-the-badge&logo=ko-fi)](https://ko-fi.com/nimaltd)

---

## 📜 License

Apache License 2.0. See [LICENSE.md](LICENSE.md).

You are free to use this in commercial and closed source products. What the license asks in return is that you keep the copyright notice and pass along the [NOTICE](NOTICE) file, so the credit travels with the code.

The test folder vendors [Unity](https://github.com/ThrowTheSwitch/Unity) under its own MIT license, kept in [test/unity/LICENSE.txt](test/unity/LICENSE.txt). It is only used for testing and is not part of what you flash to a device.
