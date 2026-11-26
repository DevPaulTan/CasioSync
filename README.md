# CasioSync (RG35XX Plus)

## ⬇️ Download

**[Click here for the latest version](https://github.com/DevPaulTan/CasioSync/releases/latest)**, then under **Assets** click `CasioSync-vX.X.X.zip` to download it.

1. Unzip it. Inside is an `APPS` folder.
2. Copy everything inside `APPS` into `Roms/APPS` on your SD card.
3. Start the app from **App Center** on your device.

Sends the Japanese **JJY** time signal through the handheld's speaker or
headphone jack, so a radio-controlled ("wave ceptor"-type) clock can set itself
where JJY can't be received. Native replacement for the web app
`web-jjy-60khz-fixed` (based on shogo82148/web-jjy, MIT): same time code, same
carrier trick (13.333 kHz → 40 kHz via 3rd harmonic, 12 kHz → 60 kHz via 5th).

The time sent is **your local time**: exact UTC from NTP servers plus the time
zone (incl. daylight saving) of your internet connection (ip-api.com). Offline
it falls back to the device clock and time zone.

## Use
1. Start **CasioSync** from App Center (it starts sending at once).
2. Device volume to maximum. Put the clock right next to the speaker, or plug in
   wired earphones and lay the cable on / around the clock (the cable works as
   the antenna, often better).
3. Start the clock's manual reception (usually hold its RECEIVE / reception
   button until the antenna mark blinks - see its manual) and wait 3-10 min.
4. Select + B turns the screen off while it sends (any button turns it on).

| Button | |
|---|---|
| A / Start | Start / stop sending |
| Left / Right | JJY 40 kHz (East) / 60 kHz (West) |
| Up / Down | Signal boost x1.0 - x10 (more distortion = stronger harmonics) |
| Y | 12 / 24 hour display |
| Select | Orange LCD light, 5 s (press again to turn off) |
| Volume + / - | Signal volume 0-100 % in 5 % steps (saved) |
| Select + B | Screen off (keeps sending) |
| Select + Start, Menu | Exit |

## Build / test (WSL Ubuntu-22.04)
`make pc rg dist`. `casio-sync --wav out.wav 125 60` writes the signal from the
next minute on (48 kHz mono) for checking with a decoder; `--shot out.bmp 5`
saves a screenshot. Verified: pulses 200/500/800 ms at 1 s spacing, markers at
0/9/19/29/39/49/59, decoded date/time/weekday and parity correct.
