# Storage Format

GrapheneDB stores an embedded database directory with these files:

- `MANIFEST`
- `graphene.data`
- `graphene.wal`
- `LOCK`

### Line endings and portability

Starting with the 0.4.1 Python package, the embedded writer uses LF on every OS for the manifest, checkpoint frames and text lattice files. Earlier Windows builds could emit CRLF after computing the manifest checksum over an LF body. Readers accept both terminators and reconstruct the logical LF body before checking the original checksum. A CR is removed only immediately before a consumed LF. Framed payload lengths, checksums, escaped user text and physical WAL byte offsets retain their existing meaning.

The manifest stays at version 1. No migration or manual conversion is required. The next successful manifest write emits canonical LF. Transfer an entire closed database directory as binary files. Never apply newline conversion to arbitrary database bytes.

The separate native reasoning workspace's ModelWorld ledger uses the existing
MWV1 format. Starting with Python package 0.4.5, the writer emits LF on all
platforms and the reader accepts LF and historical CRLF record endings. The
reader also accepts quoted multiline fields emitted by the existing writer.
The format version and event checksums remain unchanged.

Current format versions:

| Component | Version | Meaning |
|---|---:|---|
| Manifest | 1 | Text manifest with dimension, logical version, IDs, txid, checksummed body, and component format fields. |
| Storage | 2 | Node/edge records include lattice coordinates, bond metadata, defect metadata, layer coupling, and bond strength. |
| WAL frame | 1 | Text frame: `payload_length|fnv1a_checksum|payload`. |
| Lattice | 1 | Axial hex coordinates `q,r,layer`; validated bond metadata. |
| Extraction | 1 | Source-scoped external IDs stored as node metadata; relation keys, evidence metadata, source URI, and extraction run IDs stored as edge/node metadata. |

`GrapheneDB::inspect()` reports these versions:

```text
manifest_format=1
storage_format=2
wal_frame_format=1
lattice_format=1
extraction_format=1
```

It also reports operational storage counters:

```text
wal_rotate_bytes=<configured threshold, or 0 when disabled>
wal_bytes=<current graphene.wal size>
data_bytes=<current graphene.data size>
```

`GDB-GL-0` learning episodes and policy decisions do not add a record type or
format version. They are ordinary v2 nodes written through extraction v1, with
reserved `learning_*` metadata and source-scoped external identities. HypoKosh
proposals and policy evaluations are read-only and have no storage encoding.

`compact()` and byte-threshold rotation rewrite live records to `graphene.data`
and truncate `graphene.wal`. Checkpoint replacement flushes the temporary data
file, atomically replaces the canonical data file, flushes the containing
directory where supported, and then durably truncates the WAL. Derived lattice
sidecars are rebuilt from the canonical data/WAL state.

A crash between replacement and truncation leaves a WAL that overlaps the newer
data file. Replay accepts deletions the checkpoint already applied, and edges
whose missing endpoint is deleted later in the same WAL. IDs named by that WAL
stay reserved until it is truncated. An edge endpoint the WAL does not explain
still fails open with `EdgeInvalid`. No record or format version changed.

The manifest's `version`, `next_node_id` and `next_edge_id` are lower bounds on
open. Checkpoints discard deleted rows, so the surviving rows alone would let
their IDs and snapshot numbers be reused. A checkpoint therefore replaces the
manifest before it truncates the WAL. These fields were always written; older
readers ignore them, so opening a database with an older version can still reuse
IDs.

Edge `confidence` and `bond_strength` are decimal text that reads back to the
exact value. Earlier versions kept six decimals. Both forms use the same field
and are readable by old and new versions, so the storage version is unchanged.
Extraction replay also accepts a stored value equal to the requested value
rounded to six decimals.

Numbers are written with `.` and without digit grouping, whatever locale the
host application selects. Edge numbers written with a decimal comma by an
earlier version, under such a locale, are still read.

## Compatibility

Storage v2 reads the older v1 node and edge field counts used before lattice metadata existed. Missing lattice fields are treated as absent coordinates and default bond metadata.

The compatibility contract is:

- v1 data records can be opened by the current reader.
- v2 lattice records can be opened by the current reader.
- An invalid, unterminated final WAL fragment is treated as a torn tail and is
  replayed through the last valid frame. The fragment is truncated before the
  WAL is reopened for append.
- A malformed or checksum-invalid complete WAL frame is corruption and fails
  open.
- Uncommitted WAL transactions are ignored.
- Future incompatible format changes must bump `kStorageFormatVersion` and add fixture coverage before release.

## Local adapter conventions

The local memory adapter adds no record type and no format version. Removing a relationship writes an ordinary node whose `local_unlink` metadata names the hidden edge. Earlier adapters open the database and ignore that node, so they still show the removed relationship. Forgetting a memory uses `DELETE_NODE` records followed by a checkpoint. A workspace created with an embedder uses that vector dimension and can be opened only by an adapter that supplies it.

## Manifest Validation

Open validates:

- manifest header
- checksum over the body before the `checksum=` line
- numeric fields
- required `dimension`
- required `next_txid`
- unsupported future component format versions

Corrupt manifests fail with `DataCorrupt`; unsupported future formats fail with `UnsupportedMode`.

## Non-Goals

The format is currently an embedded text/framed storage format, not a stable cross-language binary wire format. It is designed for local durability, testability, and compatibility gates first.

Atomic lifecycle batches use the existing `DELETE_NODE`, `PUT_NODE` and `PUT_EDGE` WAL records inside one `BEGIN`/`COMMIT` transaction. There is no durable-format version change. Uncommitted lifecycle batches are ignored by existing replay.

## Derived vector-graph cache

FAISS databases may hold `graphene.hnsw` (magic `MBHNSW01`), a host-local cache of the built graphs. It is not part of the durable format: the manifest, data and WAL versions are unchanged, `backup` does not copy it, and deleting it only costs a rebuild. Older builds ignore it and do not remove it, so delete it by hand if you downgrade and then erase data. See [Vector index](VECTOR_INDEX.md).
