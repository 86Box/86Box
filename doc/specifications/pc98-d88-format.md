# In-place D88 track formatting

The D88/D77 backend accepts FORMAT TRACK for an existing track when its sector
count, CHRN order, N values, stored payload lengths and encoding match the
requested format. Nonsequential and interleaved IDs are accepted when their
order is unchanged. Tracks that need truncated data fields to fit the synthesized
bitstream are rejected.

On success, each sector receives the controller's fill byte. Deleted-data and
error status bytes are cleared in both the cached sector descriptors and the
container. Other sector metadata, the disk header, track offsets, file length
and all bytes outside the selected track remain unchanged. Host, image-header
and controller write protection, and the controller's write-disable setting,
prevent formatting.

The complete ID list is checked before payloads or metadata are committed.
Incremental FORMAT writes from D86F cannot modify the D88 backing buffer. After
accepting or rejecting the list, the selected side's synthesized track and turbo
sector list are rebuilt from that buffer. A rejected layout therefore remains
readable without a seek.

Creating absent tracks, changing the number or order of IDs, changing sector
sizes and reconstructing the D88 offset table remain unsupported. Persistence
uses the existing D88 writeback path; this change does not add crash-atomic file
replacement or change how host write failures are reported.

The standalone `tests/floppy/d88` suite exercises FORMAT through the native PC-98
ports and production FDC/D86F/backend, in normal and turbo modes on both heads.
Synthetic-image comparisons check the full file after accepted and rejected
commands; READ ID/READ DATA check immediate visibility and reopened media.
