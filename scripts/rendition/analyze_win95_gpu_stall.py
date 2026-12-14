#!/usr/bin/env python3
"""Summarize Win95 Rendition GPU stalls from an 86Box log; diagnostic only."""
import argparse
import collections
import re
from pathlib import Path

PATTERNS = {
    'core_fault': 'RDV2X CORE FAULT:',
    'graphics_fault': 'RDV2X CORE FAULT GRAPHICS:',
    'fifo_write_failed': 'RDV2X FIFO WRITE FAILED:',
    'fifo_staged': 'RDV2X FIFO STAGED:',
    'engine_status': 'RDV2X ENGINE STATUS:',
    'gpu_command': 'RDV2X GPU COMMAND:',
    'fifo_reject': 'RDV2X FIFO REJECT',
}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('log', type=Path, help='86box.log written by the patched build')
    ap.add_argument('--tail', type=int, default=8, help='lines shown per category')
    args = ap.parse_args()
    groups = collections.defaultdict(lambda: collections.deque(maxlen=max(1, args.tail)))
    totals = collections.Counter()
    queue_samples = []
    retire_samples = []
    with args.log.open('r', encoding='utf-8', errors='replace') as stream:
        for line in stream:
            if 'RDV2X ENGINE STATUS:' in line:
                queued = re.search(r'host_fifo_pending=(\d+)', line)
                retired = re.search(r'retired=(\d+)', line)
                if queued:
                    queue_samples.append(int(queued.group(1)))
                if retired:
                    retire_samples.append(int(retired.group(1)))
            for key, marker in PATTERNS.items():
                if marker in line:
                    totals[key] += 1
                    groups[key].append(line.strip())
                    break
    print(f'GPU diagnostic summary: {args.log}')
    for key in PATTERNS:
        print(f'  {key}: {totals[key]}')
        for line in groups[key]:
            print('    ' + line)
    if totals['core_fault'] or totals['graphics_fault']:
        print('\nRISC/graphics fault observed. The instruction and graphics state above'
              ' are the next evidence to investigate; this alone does not prove cause.')
    elif totals['fifo_write_failed']:
        print('\nA host FIFO write could not be staged. Check allocation limits,'
              ' RISC state and the surrounding command packet.')
    elif queue_samples and queue_samples[-1] and len(queue_samples) > 1 and \
            queue_samples[-1] == queue_samples[-2] and \
            retire_samples and retire_samples[-1] == retire_samples[-2]:
        print('\nThe input queue remains nonempty without recent RISC retirement.'
              ' Inspect HoldRISC, instruction/input/output stalls, and fault state;'
              ' this is a suspected deadlock, not proof of its cause.')
    elif totals['fifo_staged']:
        print('\nHost FIFO backpressure was staged, so the submitted dwords were not'
              ' immediately discarded. Check later ENGINE STATUS for queue drainage.')
    else:
        print('\nNo instrumented fault or full-FIFO event found. If the guest remains'
              ' hung, inspect recent GPU_COMMAND lines and other device logs.')


if __name__ == '__main__':
    main()
