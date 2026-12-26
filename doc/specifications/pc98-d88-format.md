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
uses the D88 writeback path, which does not provide crash-atomic replacement.
