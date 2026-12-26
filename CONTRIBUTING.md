# Contributing

Thanks for wanting to help. Bug reports, fixes and new features are all welcome.
There is no contributor agreement to sign: under section 5 of the Apache Licence
2.0, anything you submit for inclusion is covered by the project's own licence.

## Reporting a bug

Open an issue and include the STM32 family, the ADC and the timer as CubeMX has
them, the timer's clock and the `mhz` you gave `pm_init()`, your two sensors, the
error value you got back, and the smallest piece of code that shows the problem.
For a wrong value, `cal` and the four `raw_` members of the handle say most of it.
A failing test is even better, see below.

## Making a change

1. Add or update a test in `test/test_pm.c` that fails before your change and
   passes after it. The tests have mains, a load, two sensors, an ADC, a timer
   and a DMA of their own. If a change cannot be covered by a test, say why in
   the pull request.
2. Run the tests:

   ```bash
   python test/run_tests.py
   ```

   The suite is built twice, for a DMA that counts values and for the GPDMA,
   which counts bytes.

3. Match the existing code style. The short version: 4 spaces and no tabs, Allman
   braces, `snake_case`, every file scope name prefixed with `pm_`, a Doxygen
   block on every public function, section banners at 103 columns, and comments
   in plain 7-bit ASCII with no em dashes. A `.clang-format` in the project root
   handles the mechanical parts:

   ```bash
   clang-format -i src/pm.c src/pm.h
   ```

4. Keep it free of floating point, and the layers apart. `src/pm.h` includes only
   the standard headers and `main.h`, for the HAL's ADC, timer, DMA and
   `HAL_GetTick()`, and `src/pm.c` adds `osal.h` for its one pause. That is what
   lets the tests replace all of them on a PC.

## What CI checks

Every pull request runs two jobs, and both must be green:

- the full test suite on Ubuntu, with `-Wall -Wextra -Wpedantic -Werror -Wundef`
- a cross compile of `src/pm.c` for Cortex-M0, M0+, M4, M7 and M33, with both
  kinds of DMA, and for every RTOS osal knows, with the same warning settings

Warnings are errors, so a build that warns will not merge.

## Questions

Open an issue, or reach me at nima.askari@gmail.com.
