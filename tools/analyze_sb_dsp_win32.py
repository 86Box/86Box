#!/usr/bin/env python3
"""Validate a captured DSPWIN data disk, main WAV and raw automation MIDI trace."""
import argparse
from pathlib import Path
from collections import Counter
import json
import math
import struct
import wave

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--image', type=Path, required=True)
parser.add_argument('--audio', type=Path, required=True)
parser.add_argument('--midi-json', dest='midi', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
if not __debug__:
    parser.exit(2, 'Run without -O: validation assertions must remain enabled.\n')
args.output.mkdir(parents=True, exist_ok=True)
folder = args.output

disk = args.image.read_bytes()
bps, spc, reserved, fats, entries, sectors, media, spf = struct.unpack_from('<HBHBHHBH', disk, 11)
assert len(disk) == 1474560 and bps == 512 and spc == 1 and fats == 2 and sectors == 2880 and media == 0xf0
first_root = reserved + fats * spf
first_data = first_root + (entries * 32 + bps - 1) // bps
fat = disk[reserved * bps:(reserved + spf) * bps]
result_dir = folder / 'results'
result_dir.mkdir(exist_ok=True)
for pos in range(first_root * bps, first_root * bps + entries * 32, 32):
    entry = disk[pos:pos + 32]
    if entry[0] == 0:
        break
    if entry[0] == 229 or entry[11] & 0x18 or entry[11] == 0x0f:
        continue
    name = entry[:8].decode('ascii').rstrip() + '.' + entry[8:11].decode('ascii').rstrip()
    if name not in {'DSPWIN.TXT', 'CAP0.PCM', 'CAP1.PCM', 'CAP2.PCM'}:
        continue
    cluster, size = struct.unpack_from('<HI', entry, 26)
    data = bytearray()
    seen = set()
    while 2 <= cluster < 0xff8 and len(data) < size:
        assert cluster not in seen and cluster < sectors - first_data + 2
        seen.add(cluster)
        start = (first_data + (cluster - 2) * spc) * bps
        data += disk[start:start + spc * bps]
        offset = cluster + cluster // 2
        value = fat[offset] | fat[offset + 1] << 8
        cluster = (value >> 4 if cluster & 1 else value) & 0xfff
    assert len(data) >= size
    (result_dir / name).write_bytes(data[:size])

text = (result_dir / 'DSPWIN.TXT').read_text()
assert text.rstrip().endswith('COMPLETE failures=0 skips=0'), text[-800:]
report = {'guest_pass_checks': sum(line.startswith('PASS') for line in text.splitlines()),
          'guest_failures': 0, 'guest_skips': 0,
          'formats': [line for line in text.splitlines() if line.startswith(('PLAY', 'RECORD'))]}
report['adc'] = []
for name, rate, bits, channels in [('CAP0.PCM', 11025, 8, 1), ('CAP1.PCM', 22050, 16, 1), ('CAP2.PCM', 44100, 16, 2)]:
    raw = (result_dir / name).read_bytes()
    assert len(raw) == rate * channels * (bits // 8)
    samples = list(raw) if bits == 8 else list(struct.unpack('<' + 'h' * (len(raw) // 2), raw))
    item = {'file': name, 'bytes': len(raw), 'sample_rate': rate, 'channels': []}
    for channel in range(channels):
        data = samples[channel::channels]
        mean = sum(data) / len(data)
        data = [x - mean for x in data]
        energy = sum(x*x for x in data)
        co = sum(x * math.cos(2*math.pi*1000*i/rate) for i, x in enumerate(data))
        si = sum(x * math.sin(2*math.pi*1000*i/rate) for i, x in enumerate(data))
        fraction = 2 * (co*co + si*si) / (len(data) * energy) if energy else 0
        rms = math.sqrt(energy / len(data))
        assert fraction > .95 and rms > (1 if bits == 8 else 100)
        item['channels'].append({'mean': mean, 'rms': rms, 'tone_energy_fraction': fraction})
    report['adc'].append(item)

capture = json.loads(args.midi.read_text(encoding='utf-8'))
expected = bytes(v for repeat in range(6) for note in range(48, 64) for v in (0x91, note, 0x60, 0x81, note, 0))
actual = bytes.fromhex(capture['data'])
origins = bytes.fromhex(capture['global_stream'])
assert not capture['lost'] and actual == expected and origins == bytes([1]) * len(actual)
report['midi'] = {'expected_bytes': len(expected), 'actual_bytes': len(actual), 'matched': True,
                  'mcu_uart_bytes': sum(origins), 'lost': capture['lost']}
(folder / 'midi-capture.json').write_text(json.dumps(capture, indent=2))

with wave.open(str(args.audio), 'rb') as wav:
    assert wav.getsampwidth() == 2 and wav.getnchannels() == 2
    rate = wav.getframerate()
    frames = wav.getnframes()
    raw = wav.readframes(frames)
samples = struct.unpack('<' + 'h' * (len(raw) // 2), raw)
active = []
quantum = rate // 200
window_seconds = quantum / rate
for start in range(0, frames - quantum, quantum):
    channels = [samples[start * 2 + ch:(start + quantum) * 2:2] for ch in range(2)]
    ac = max(math.sqrt(max(0, sum(x*x for x in a)/len(a) - (sum(a)/len(a))**2)) for a in channels)
    if ac > 100:
        active.append(start / rate)
assert active, 'No PCM waveform reached the main output'
groups = []
for time in active:
    if not groups or time - groups[-1][-1] > window_seconds * 1.02:
        groups.append([])
    groups[-1].append(time)
tones = []
other_audio = []
for group in groups:
    if len(group) * window_seconds < .75:
        continue
    begin = round((group[0] + .1) * rate)
    end = round((group[-1] - .05) * rate)
    # Five-ms windows separate the intentional 25-ms abort/reopen tone from
    # the full queued playback. Require six long post-pause segments;
    # the short abort tones cannot satisfy the 750-ms duration gate.
    # The probe emits a bipolar two-level square wave. Record unrelated
    # guest audio separately; a missing/distorted probe tone still fails the
    # requirement for six complete matching segments and their pitch checks.
    signature = Counter(samples[begin*2:end*2:2]).most_common(2)
    fraction = sum(n for _, n in signature) / (end-begin)
    if fraction < .95 or len(signature) != 2 or min(x for x,_ in signature) >= 0 or max(x for x,_ in signature) <= 0:
        other_audio.append({'start_seconds': group[0], 'duration_seconds':len(group)*window_seconds,
                            'two_level_fraction':fraction})
        continue
    channels = []
    for ch in range(2):
        data = samples[begin * 2 + ch:end * 2:2]
        mean = sum(data)/len(data)
        crossings = [i for i, (a, b) in enumerate(zip(data, data[1:])) if a <= mean < b]
        assert len(crossings) >= 300
        periods = [b-a for a, b in zip(crossings, crossings[1:])]
        assert max(periods) / rate < .003
        # Use complete cycles: the window can include a constant held DAC
        # value after reset/reopen, which must not lower the measured pitch.
        frequency = (len(crossings)-1) * rate / (crossings[-1]-crossings[0])
        assert abs(frequency - 500) < 10, frequency
        channels.append(frequency)
    tones.append({'start_seconds': group[0], 'duration_seconds': len(group)*window_seconds, 'channel_hz': channels})
assert len(tones) == 6, tones
report['output'] = {'sample_rate': rate, 'frames': frames,
                    'peak': max(map(abs, samples)), 'active_5ms_windows': len(active), 'pcm_tones': tones, 'other_guest_audio':other_audio}
(folder / 'validation.json').write_text(json.dumps(report, indent=2) + '\n')
print(json.dumps(report, indent=2))
