# Cooee NR: training the noise-reduction networks (voice and CW)

The network behind NR type Neural for voice (`dsp/ap_cnr.c`). It is a small causal
band-split RNN at 9.6 kHz:
- **Frames:** 288-sample sqrt-Hann frames every 96 samples (10 ms).
- **Bands:** 12, covering 0–4 kHz.
- **Each block:** a GRU along time in every band (the bands share its weights), then a
  3-band convolution across the bands.
- **Output:** a gain per bin.

It is trained on clean speech passed through a simulated SSB path, mixed with real noise
recorded from the radio. HamNoise v3 serves as a reference and as an optional teacher.

Needs: a CUDA GPU, PyTorch, numpy, scipy and soundfile, plus node (only to run v3). Run
the Python with `-I`. The scripts add their own directory to the path.

## Data

1. **Noise from the radio.** Record I/Q on several bands (60 s each). Use the
   `usbaudio` console command, then
   `arecord -D hw:SDR,1 -f S16_LE -r 160000 -c 2 -t raw iq_<kHz>.raw`.
   Cut each recording into USB channels through the firmware's own receive chain:

       cc -O2 -std=gnu11 -I../../dsp -I../../decoders -I../../third_party/ft8_lib ../../host/iq_chan.c \
          ../../dsp/rx_chain.c ../../dsp/rds.c ../../dsp/noise_blanker.c \
          ../../third_party/ft8_lib/fft/kiss_fft.c ../../third_party/ft8_lib/fft/kiss_fftr.c -lm -o iq_chan
       ./iq_chan iq_7150.raw ch/7150 -75000 72000 3000
       python -I chan_stats.py ch        # noise / busy / carrier per channel -> ch/chan_stats.tsv

   More noise, from public KiwiSDR receivers around the world, and a voice test set: see
   [`kiwi/README.md`](kiwi/README.md). The KiwiSDR bank is in the same format; append it to
   `noise.f16` and its index.
2. **Speech.** LibriSpeech train-clean-100 (openslr.org/12, CC BY 4.0). dev-clean
   provides the validation speech.
3. **Banks at 9.6 kHz:**

       python -I prep.py speech LibriSpeech/train-clean-100 speech_100.i16
       python -I prep.py speech LibriSpeech/dev-clean speech_dev.i16
       python -I prep.py noise ch noise.f16
       python -I kiwi/prep_iq.py KIWI_OUT noise_iq.f16      # complex noise for the AM path

`sim.py` builds each training example on the fly:
- **Speech:** pieces with pauses between them.
- **Transmitter:** optional clipping.
- **SSB passband:** random edges.
- **Mistuning:** ±60 Hz (standard deviation).
- **Fading:** flat Rician and two-path selective.
- **Receiver:** the 2.8 kHz filter.
- **Noise:** one or two real channels, sometimes with heterodynes or keyed carriers added.
- **SNR:** -5 to +25 dB; 7 % of examples are noise only.
- **Level:** random, -30 to +10 dB.

The target is the speech after the channel.

With `--noise_iq`, 20 % of the examples go through an AM path instead:
- **Transmitter:** speech processing, audio bandwidth 2.5–4.5 kHz, modulation depth 30–100 %
  (overmodulation clips).
- **Fading:** flat Rician and two-path selective, on the carrier and sidebands together.
- **Noise:** one or two real complex channels from the KiwiSDR I/Q, added before the
  detector at a carrier-to-noise ratio of 7–42 dB in the filter, sometimes with heterodynes.
- **Receiver:** the radio's AM demodulator (`dsp/rx_chain.c`): a complex filter of
  ±2.5–4.2 kHz, the envelope, the carrier tracker and an optional 100 Hz low cut.

So the noise is two-sided and as wide as the AM filter, and weak signals show the detector's
threshold effect. The SSB channel bank cannot stand in for this, because it is real and ends at 2.8 kHz.

Validation uses the last 5 % of each speech bank. For noise it holds out whole receivers,
about 1 in 20 (`sim.held_out`), so validation never hears a receiver that training heard.

## Training

    python -I train.py runs/final_sup --speech speech_100.i16 --noise noise.f16 \
        --N 32 --blocks 4 --bh 16 --layout k12 --mix conv --shared_dec 1 --steps 60000

The validation set `val.npz` (in the parent of the run folder) is made once, with a fixed seed,
from held-out speech and noise. The log reports SI-SDR on it, and `model.pt` keeps the best
checkpoint. Start a new runs folder when the noise or the simulation changes: an old `val.npz`
is reused as it is.

To compare models on the SSB path alone, the AM path alone and any earlier set:

    python -I eval_val.py runs2 --speech speech_dev.i16 --noise noise.f16 --noise_iq noise_iq.f16 \
        --old runs/val.npz runs/final_dist/model.pt runs2/X/model.pt

On real on-air speech (the KiwiSDR voice test set):

    python -I kiwi/eval_clips.py KIWI_OUT runs/final_dist/model.pt runs2/X/model.pt

For distillation from HamNoise v3, first label a fixed set with v3, then train with an
extra v3 target:

    python -I gen_distill.py distill 12000 --speech speech_100.i16 --noise noise.f16 \
        --v3run v3batch.mjs --wasm denoise.wasm
    python -I train.py runs/final_dist ... --distill distill --alpha 1

`v3batch.mjs` and `v3run.mjs` (here) run HamNoise v3's `denoise.wasm` under node. The WASM is
MIT licensed, from e04/HamNoise. It gets no imports beyond its own memory.

## Checks and export

    python -I stream_ref.py runs/X/model.pt runs/val.npz     # frame-by-frame form == batch model
    python -I v3_eval.py runs/val.npz v3run.mjs denoise.wasm v3val    # v3 on the same set
    python -I fw_eval.py runs/val.npz NR_FILE fwval neural 10          # the firmware chain
    python -I export_c.py runs/X/model.pt ../../dsp NAME     # dsp/ap_cnr_cfg.h, ap_cnr_q8.h, host/cnr_golden.h

The export also writes `host/cnr_golden.h`, which `make -C host test` uses: `test_cnr`
checks the C engine against PyTorch, and checks that sliced runs equal whole hops. On the
radio, the console command `nrbench` times the network per hop and per part.

## The CW network

The radio's CW network (`c12`) has the voice network's engine and shape, with bands made
for CW: 100 Hz wide from 133 to 733 Hz, 133 Hz wide up to 1267 Hz, and one band above.

    python -I train.py runs_cw/c12 --task cw --speech SPEECH.i16 --noise noise.f16 \
        --N 32 --blocks 4 --bh 16 --layout c12 --mix conv --shared_dec 1 --steps 40000
    python -I export_c.py runs_cw/c12/model.pt ../../dsp c12 cw     # dsp/ap_cnr_cw_q8.h, host/cnr_cw_golden.h

- `sim_cw.py` makes the examples: keyed Morse (10-45 WPM, hand-sent or machine, chirp,
  drift, fading, other CW in the passband) over the real noise bank. `--task cw` trains on
  them (the speech file is not used).
- `cw_eval.py` scores noise reduction by what the radio's two CW decoders can still read
  (`host/cw_file`: decoders/cw_rx and DeepCW), and by SI-SDR, from -8 to +16 dB SNR in
  500 Hz. `--real DIR` uses strong on-air clips with real noise added instead of simulated
  CW; `kiwi/collect_cw.py` collects them from public KiwiSDRs.
- The export's shape must match `ap_cnr_cfg.h` (the voice network's); only the band
  widths and the weights may differ.
