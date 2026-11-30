# HF APRS for FXP v2.0

The plugin monitors and sends 300-baud AFSK AX.25 APRS on an FTX-1 with FXP v2.0 firmware. It uses the 800 × 480 palette, top bar and softkeys shared by the other FXP modems.

## Install and use

1. Copy **APRS.FXP** to the SD card at **FTX-1/PLUGINS/APRS.FXP**. Open **FUNC → PLUGINS → HF APRS**.
2. Select **SETUP** and choose **10.1476 MHz USB** or **10.1510 MHz LSB** on VFO A for the 30 m channel. Both settings use the same two on-air frequencies, 10.1492 and 10.1494 MHz. The main dial supports manual tuning. Both tones need to pass through the receiver filter.
3. Tap a received row to see its summary and monitor-format frame. The list keeps the latest 24 valid packets in memory. **OLDER**, **NEWER** and the sub dial scroll.
4. Open **COMPOSE**. Confirm your callsign, then select **STATUS**, **MESSAGE** or **POSITION**. Enter position as degrees and decimal minutes, for example **2230.12N** and **11405.67E**. Short messages use one-shot APRS delivery without a message ID. The draft and local callsign override last for the current plugin session.
5. Open **PREVIEW**, check the packet and dial frequency, then tap **CONFIRM TX**. Keep receiver squelch open for signal sensing. **STOP TX** or the physical Back key cancels a pending or active transmission.

## Protocol and runtime

The modem reads 16 kHz PCM from the FXP v2 audio interface. It demodulates AFSK with offset hypotheses of 0, ±60 and ±120 Hz, recovers symbol timing, reverses NRZI and HDLC bit stuffing, and checks the FCS before accepting AX.25 UI frames. The monitor summarizes status, messages and compressed or uncompressed positions. It labels other common packet types and displays their printable payload.

TX uses VFO A in simplex USB or LSB. After a randomized quiet interval with fresh audio, the plugin requests a short PTT lease, streams phase-continuous audio, drains the final samples and returns to RX. The busy detector relies on local audio. Hidden stations can still collide. Each confirmation sends one packet using a direct AX.25 path.

The supported air format is plain AX.25 UI at 300 baud with a 200 Hz tone shift. FX.25 signals can be received when their plain AX.25 frame passes the FCS check.

## Build and verify

~~~powershell
python -B fxp/build_fxp_release.py --aprs-only
python -B fxp/tests/test_aprs_fxp.py --artifacts work/fxp_build/aprs-preview
~~~

The standalone build writes **outputs/fxp-v2.0-aprs/sd/FTX-1/PLUGINS/APRS.FXP**. The full FXP v2.0 build also includes the plugin. The simulator exercises independent AX.25 vectors and captures the transmitted PCM for independent decoding.

[APRS protocol reference](https://www.aprs.org/doc/APRS101.PDF) · [George Smart on shortwave APRS](https://www.george-smart.co.uk/aprs/aprs-on-hf/)
