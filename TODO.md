### TODO

 - Improve docs, especially for the command-line tool.
 - Detect non-json, non-au files, at least simple cases.
 - Compressed encoding of doubles: done, as format version 2, which is now
   the default. See "Compressed doubles" below.
 - Binary values: done, also in format version 2 (marker 0x1e). `au::Binary`
   in C++; decoded to json as base64 by default, or with `--binary hex` or
   `--binary escaped`. Grep patterns don't match them yet: what should a
   pattern match against, the raw bytes or one of the renderings?
 - Strings decoded to json: done. Valid UTF-8 is decoded as UTF-8 and written
   as `\u` escapes (`café` is `"caf\u00E9"`), so the output stays pure ASCII.
   Anything that isn't valid UTF-8 is written a byte at a time as Latin-1
   `\u00XX` escapes, exactly as every non-ASCII string used to be.
 - Gotcha, for docs and for anyone writing byte data as strings: `au cat |
   au enc` doesn't round-trip strings holding non-UTF-8 bytes. `au cat` writes
   byte 0xE8 as `\u00E8`, which is U+00E8 to a json reader, and `au enc` then
   stores that as the two UTF-8 bytes C3 A8. (Prod `hMACSignature` fields do
   this, for instance.) Nothing on the decode side can fix it, since the json
   can't say whether `\u00E8` meant a character or a byte. Writing such data
   with `au::Binary` avoids the corruption: its rendering is plain ASCII, so
   the base64 (or hex) survives intact, though it comes back as an ordinary
   string rather than a binary value. Use `au cat -e` / `au grep -e` to copy
   au data, which preserves every value, and its type, exactly. A related, smaller loss: `au enc` turns timestamp-shaped strings
   back into timestamps, which `au cat` writes with all nine fractional
   digits, so `...49.774541` comes back as `...49.774541000`.
 - The json parser in the encoder chokes on `nan` rather than `NaN`, but there
   isn't any kind of error. Why? Note it's worse than that: `au enc` on a
   document containing `NaN` writes a *malformed* record (an object start with
   no key, no matching end, and a length that doesn't match), which then can't
   be decoded at all. Reproduce with `echo '{"a":NaN}' | au enc`.
 - Teach `tail` to do `n` records rather than bytes from end.
 - `stats`: count pos/neg int representations
 - Configurable encoding:
   - Parameters args to `enc` and `-e`?
   - Allow to intern small strings?
   - Allow to intern doubles (see double-encoding above)?
   - Allow to pre-populate dictionary and control dictionary flush/rebuild
     logic?
 - `-e` arg to `tail`
 - scan-buf-size arg to `grep` (for bisect)
 - Add grepping of content of keys. (This is just a bit different from `-k`...)
 - The gzip handling code has an extra layer of buffering. There's the buffer
   in the FileByteSource and then an `output_` buffer in ZipByteSource, and
   data is pointlessly copied between. This is an artifact of lifting the gzip
   code from `zindex`, but it would be good to clean that up and eliminate the
   intermediate buffer. (Seekable zstd has the same copy, from its frame
   buffer.) Low priority: the copy is a few percent of decompression time at
   most. Now that AuByteSource owns the read window, the decompressing sources
   could point it directly at their own output instead.

### Consider

 - It would be nice for `au` to be able to run a persistent daemon (or some such
   approach) to be able to support a large number of repeated binary searches
   into the same file for values of the same key. By incrementally building a
   binary search tree, we should be able to get a nice speedup, not to mention
   avoiding the overhead of loading the index every single time, etc.
 - Automatically build in-memory index when binary searching non-indexed gzip
   file? This is potentially very time-consuming, so might not be a good idea
   to do it transparently. But with a command-line option, maybe?
 - Might be nice to have a slice command:

       au slice -k eventId 123412321321 13412312312
       au slice -k estdEventTime 2018-05-16T14:40:00 2018-05-16T15:40:00

   So far, I haven't really needed this, as I've been able to do everything I
   need by grepping with timestamp truncation and/or context. But it would
   be necessary for certain cases.
 - Combine small-int and varint encoding? Burns another bit in the marker (or
   at least one value)...

### Compressed doubles

Implemented as format version 2, which `AuEncoder` writes by default
(`AuEncoder::Doubles::Compact`), and so do `au enc`, `au cat -e` and
`au grep -e`. `au enc --no-compact-doubles` (`AuEncoder::Doubles::Raw`)
writes version 1 for readers that predate it. `au zindex` files hold no
doubles and stay at version 1. Readers accept versions 1 and 2. It uses the
free marker bytes 0x10-0x1f:

| marker      | meaning                                                  |
|-------------|----------------------------------------------------------|
| 0x10        | same bits as the previous double in this value record    |
| 0x11 varint | same bits as the double `n` back in this value record    |
| 0x12        | +0.0                                                     |
| 0x13+k      | zigzag varint significand / 10^k, k = 0..10              |
| 0x1e varint | binary value: that many raw bytes follow                 |
| 0x1f        | reserved                                                 |

Everything else, including -0.0, NaN, Inf and full-precision values, stays
as raw `Double` (0x03). Decimals are verified bit-exact before they're used.
The back-reference window is 256 doubles, and history resets with each value
record. Float32 was left out: it covered 0.2% of values, which isn't worth a
marker.

Motivating corpus: a 9.3GB, 10M-record feature log of 8-decimal-place values
(~78 doubles per record, 90% of the v1 stream):

|                            | json   | au v1  | au v2  |
|----------------------------|--------|--------|--------|
| full file                  | 9.32GB | 7.85GB | 3.10GB |
| first 1M records           | 925MB  | 782MB  | 306MB  |
| first 1M records, gzip     | 156MB  | 198MB  | 90MB   |
| first 1M records, zstd -3  | 78MB   | 85MB   | 47MB   |

Encoding costs about 19ns per double: +27% CPU on that double-heavy file, and
within noise on typical audit logs (a Lynx-apollo-ge audit, 3% doubles: 17.9s
either way for 1M records, 1.2% smaller; Heimdall and Hydronium audits, ~no
doubles: no difference). Decoding speed is unchanged. Scale 8 is
50% of the values here, which is why the scale range in the marker goes to
10 rather than 7 as first proposed below. It stops at 10, not 12, to leave two
markers free (one is now binary values, the other reserved): scales 11 and 12 were 88 of 3.0M doubles in an Apollo audit, so
storing those raw costs nothing measurable.

`au stats` reports every format version seen (a concatenated file can mix
them) and breaks doubles down by how they're actually stored. `--doubles`
measures projections against the stored size, and includes a projection of
the version 2 encoding itself, which on a version 2 file should equal what is
stored. Its json adds `bytesActual` and `bytesCompact`, and `bytesToday`
still means the raw size, so older output still aggregates.

The original measurement, which concluded this wasn't worth doing for our
own logs, follows.

Doubles are stored as a marker plus 8 raw bytes. Compressing them was measured
against a large input corpus (~2000 files, 300GB compressed, 1.40TB of au data)
with `au stats --doubles`, and the answer was no.

Whole corpus:

|                                  | bytes   | share of stream |
|----------------------------------|---------|-----------------|
| doubles, as stored today         | 12.9 GB |           0.90% |
| saving, per-value tiers          | 8.64 GB |           0.60% |
| saving, + record-local repeats   | 9.80 GB |           0.69% |
| saving, + record-local xor delta | 9.84 GB |           0.69% |

Doubles are simply too rare to matter, in our corpus. Only 5% of our files
contain any double values at all, and in those files doubles are still only
3.9% of bytes.

Where they do occur, the scheme works well (73% of double bytes would go away)
so if this is ever revisited for a corpus that really is double-heavy, it's
worth remembering:

 - A decimal tier (significand / 10^scale, verified bit-exact against the
   decoder's reconstruction, falling back to raw when it wouldn't be smaller)
   covers 70% of values, 99.97% of which need a scale of 5 or less. Eight scale
   codes in the marker is plenty; an extended form is nearly dead weight.
 - Record-local back-references to an identical earlier double in the same
   record are the second most valuable mechanism, taking the saving from 62% to
   73% of double bytes. 45% of doubles are identical to the immediately
   preceding one. This is cheap: a value record is always decoded from its own
   start, so the state is trivially reconstructible.
 - Byte-granular XOR against the preceding double is worthless: 73.1% vs 72.9%.
   Half of all adjacent pairs are already identical (caught above), and of the
   rest most differ in 7 or 8 of their 8 bytes. Bit-granular Gorilla-style
   packing would do better but conflicts with au being byte-aligned throughout.
 - Do not expect a bigger win on the gzipped size. The intuition that raw IEEE
   doubles are incompressible does not hold here: only 6.5% of the doubles are
   distinct values, and the top one (0.1) accounts for 40 million occurrences,
   so gzip already handles them well.

Anything that predicts a double from *previous records* -- Gorilla, delta of
delta, a stream-level double dictionary -- is off the table regardless of the
numbers. A reader must be able to decode a value record found at an arbitrary
offset, which is what `tail`, `grep -o` bisect, and grep's context rewind all
depend on. The only reconstructible cross-value state is within a single
record.
