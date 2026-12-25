# KiwiSDR collection: HF noise and on-air voice

These scripts collect training noise and a voice test set from public KiwiSDR receivers.
- **Noise:** used for training (`noise.f16`).
- **Voice:** used for testing only, never for training. Broadcast AM is used for training
  and testing only and is never distributed.

## Etiquette (built into `collect3.py`)

- Only receivers whose owner allows API clients (`ext_api >= 1`).
- At least 2 channels free when it connects, and one channel per receiver.
- No receiver is used again within 1 hour. An unreachable receiver is not tried again for 5 hours.
- At most 6 receivers at once.
- Identifies as `noise-survey`.
- The receiver list comes from rx.linkfanel.net, not from the kiwisdr.com page.

## Needs

- Python 3 with numpy, scipy and matplotlib. Run all scripts with `-I`.
- kiwiclient (github.com/jks-prv/kiwiclient). Read it before you use it.
- The EiBi broadcast schedule (eibispace.de, `sked-b26.csv` or the current season).
- `host/iq_chan` (see `../README.md`).
- `host/nr_file`:

      R=../../..; F=$R/third_party/ft8_lib; H=$R/third_party/hamnoise
      cc -O2 -std=gnu11 -DCOOEE_NN=1 -DCOOEE_HN=1 -DCOOEE_CNR=1 -I$R/host -I$R/dsp -I$R/decoders -I$F \
         -I$H/include -I$H/generated $R/host/nr_file.c $R/dsp/rx_chain.c $R/dsp/rds.c $R/dsp/audio_proc.c \
         $R/dsp/ap_nr.c $R/dsp/noise_blanker.c $R/dsp/ap_hamnoise.c $R/dsp/ap_hamnoise_net.c $R/dsp/ap_cnr.c \
         $H/src/denoise_audio.c $H/src/denoise_gru.c $F/fft/kiss_fft.c $F/fft/kiss_fftr.c -lm -o nr_file

Keep downloaded tools and data out of this folder.

## Run

    python3 -I collect3.py OUTDIR $PWD KIWICLIENT_DIR EIBI.csv NR_FILE IQ_CHAN [MAX_HOURS]

The collector stops when every target is met, or after MAX_HOURS. It can be stopped and
started again at any time: it reads its counts back from `OUTDIR`. To run one session of
a single kind as a test, set `ONE=noise`, `ONE=voice`, `ONE=am` or `ONE=spot`.

Targets (at the top of `collect3.py`):
- **Noise:** 30 h from at least 150 receivers, at least 2 h in each 3-hour slot of
  receiver local time, and hours per band group.
- **SSB voice:** 50 clips, at least 10 each of strong, medium and weak.
- **AM voice:** 40 clips, at least 8 of each tier.

## Output (`OUTDIR`)

| Path | Contents |
|---|---|
| `bank/*.f16`, `bank/index.tsv` | noise channels at 9.6 kHz, normalised (the format of `noise.f16`) |
| `iq/` | the I/Q recordings from the receivers, 12 kHz |
| `test/` | voice clips as the radio would play them (16 kHz, NR off) |
| `manifest.jsonl` | one line per recording: receiver, place, frequency, scores, result |
| `progress.json`, `run.log`, `run.err` | progress and logs |

## Review the voice clips

The automatic voice check passes a lot of clips that are not speech. In the first review,
34 % of SSB clips and 45 % of AM clips were rejected. Listen to every clip before you use it.

1. `python3 -I review_page.py OUTDIR pending` builds `OUTDIR/review2/index.html`.
   It shows a spectrogram and a player for each clip, and a "reject" box.
2. Apply the reject list. In `manifest.jsonl`, rejected clips get `voice_ok: false`,
   `review: rejected`, and their audio moves to `test/rejected/`. All other pending clips
   get `review: accepted`.
3. `python3 -I clean_rules.py OUTDIR` applies the rules again: no digital segments, no
   jammers, at most 3 SSB clips per receiver and 6 AM clips per station.

## Use in training and testing

- `bank/`: append to `noise.f16` and its index (the same format).
- `prep_iq.py OUTDIR noise_iq.f16`: complex noise from the I/Q of the noise sessions, for the
  AM training path (`sim.py`, `train.py --noise_iq`).
- `eval_clips.py OUTDIR MODEL.pt [...]`: scores models on the accepted voice clips. Real clips:
  the change in speech level and in the gaps between words. Synthetic clips: SI-SDR against
  their clean original.

## Known limits

- The AM job records the strongest stations, so it gives too many strong clips and very few
  weak ones. Make weak AM clips by mixing accepted clips with recorded noise instead
  (`synth_am.py`).
- I/Q from a KiwiSDR is about ±5 kHz wide, with a narrow notch at 0 Hz.
- Noise sessions are taken in the phone segments, so many channels hold voices. Of the "busy"
  channels 42 % passed the voice check, and 11 % of the "carrier" channels. A network trained on
  them learns to remove on-air speech. Do not train on busy channels, or on carrier channels that
  pass the voice check, and use I/Q only from sessions where all 4 channels were noise. Even then,
  a network trained from scratch on this bank cut real speech much harder than the current one
  (`eval_clips.py`), so faint voices probably remain in some "noise" channels. Check every new
  model on the real clips, not only on the simulated validation sets.
