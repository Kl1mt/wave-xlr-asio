# Wave XLR ASIO

A free ASIO driver for the **Elgato Wave XLR** on Windows x64, for low-latency playing and recording
in a DAW. Elgato doesn't ship one.

It is a small user-mode DLL on top of Elgato's own driver. It opens the device in event-driven WASAPI
exclusive mode, so audio skips the Windows mixer. It can't use a smaller buffer than Elgato's driver
allows (144 samples, 3 ms).

**Status: early version.** Version 2 was used with an original Wave XLR and FL Studio 2024. Version 3
and the MK2 have not been tried on hardware yet. Reports are welcome, please attach `log.txt`.

## Use it

See [INSTALL.txt](INSTALL.txt). In short: quit Wave Link, allow exclusive mode for the Wave XLR in
Windows, run `install.bat` as administrator, choose **Wave XLR ASIO** in your DAW at **48000 Hz**.

- While a DAW uses the driver, nothing else can use the Wave XLR, including Wave Link.
- 44100 Hz isn't possible: Elgato's driver refuses it in exclusive mode. It wouldn't be faster either.
- `latency_test.exe` measures the real round trip through your headphones and microphone.

## Buffer sizes on one real PC

Original Wave XLR, FL Studio 2024, version 2, 48000 Hz:

| Buffer | Output missed |
|---|---|
| 144 (3.00 ms) | 20% |
| 160 (3.33 ms) | 3.6% |
| 192 (4.00 ms) | 0.02% |

That is why 192 is the default. A faster PC or a lighter project may manage less.

## Build

Visual Studio 2022 with "Desktop development with C++":

```
cmake -B build -A x64
cmake --build build --config Release
```

The buffering and the latency detector don't depend on Windows and have tests for any platform:

```
g++ -std=c++17 -O2 -fsanitize=address,undefined tests/engine_test.cpp -o engine_test && ./engine_test
g++ -std=c++17 -O2 tests/latency_test_unit.cpp -o latency_unit && ./latency_unit
```

## Credits

Based on [FREE-ASIO-FOR-ELGATO-WAVE-XLR](https://github.com/4kiy0/FREE-ASIO-FOR-ELGATO-WAVE-XLR) by
4kiy0 (MIT). [CHANGES.txt](CHANGES.txt) lists what is different.

Unofficial, not affiliated with Elgato or Corsair. ASIO is a trademark of Steinberg Media
Technologies GmbH.
