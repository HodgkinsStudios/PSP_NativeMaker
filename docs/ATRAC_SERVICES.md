# Experimental ATRAC context services

The ATRAC runtime supports bounded RIFF ATRAC3/ATRAC3+ parsing and an optional host decoder. `sceAtracSetData` replaces an allocated context only when initialization succeeds and the codec is compatible; failure preserves the previous valid context. `sceAtracGetChannel` reports source channels, not the decoded PCM layout. `sceAtracGetBitrate` reports nominal codec bitrate based on the frame size and codec framing. Guest output pointers and context IDs are validated.

Asset-free fixtures exercise successful replacement, rejected replacement, metadata and error paths. Complete-file decoding is separate from streaming: partial buffers with loop metadata are rejected rather than claiming incorrect loop semantics. Secondary buffers, streaming loop/trailer semantics, exact hardware codec timing and physical audio playback remain incomplete. Optional FFmpeg is supplied separately by the host.
