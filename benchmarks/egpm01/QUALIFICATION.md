# EGPM offline qualification

Keep the [preregistration](PREREGISTERED_VALIDATION.md) unchanged. The commands
below require independent custody of the data and prior reviewer approval.
They score reviewer-supplied predictions. They do not run inference or certify
semantic truth. No automated job reads either sealed QA split.

## Registration

Run from the repository root with Python 3.11 and a reviewed native build.
Preserve the pipeline commit, hardware, dependency versions, inference
commands, random seeds, quantization, model and tokenizer files, selection
procedure and cost limits. Independently record SHA-256 over the exact bytes
of each file. Package multiple inputs as a canonical, reviewed digest list.
Keep that list and originals available for inspection. Match the original
manifest and all 1,000 IDs before using the 5,296-document corpus.

```bash
gate=benchmarks/egpm01/gate_eval.py
python3 "$gate" split retrieval-report.json splits.json
```

This checks the registered population and both 100-question split digests,
stratum quotas, unique IDs, disjointness and exclusion of all eight development
questions. Keep the retrieval report separate from inference. Supply only
the authorized question subset to prediction generators.

Before inference, freeze a JSON configuration with the full lowercase
40-character Git SHA in `source_commit` and lowercase SHA-256 strings in
`dataset_sha256`, `questions_sha256`, `corpus_sha256`, `native_binary_sha256`,
`model_sha256`, `tokenizer_sha256`, `quantization_sha256`, `decoding_sha256`
and `budgets_sha256`. Record its digest independently as CONFIG_HASH.
The reviewer verifies model, dataset, configuration and budget provenance.
The CLI checks the configuration digest, binary, questions and corpus bytes.
Use trusted binaries only. Questions and corpus are separate UTF-8 JSON
objects mapping IDs to exact strings.

## Freeze without labels

For each registered question supply one JSONL row containing only `id`,
`question`, `predictions`, `costs`, `plan` and `graph`. Predictions map
`D_active_graph`, `D_active_matched_text` and `B_memo` to text. Costs map the
same arms to nonnegative seconds and integer model_calls, prompt_tokens and
completion_tokens. Use the staged plan and D_active graph record, including
retrieved IDs, exact source windows, NLI audit, names, signed edges,
candidates, full paths, decision and answer. See the synthetic fixture in
[test_qualification.py](test_qualification.py). Archive raw model responses,
control arms, environment and costs separately. A missing or truncated proof
cannot establish qualification. Do not drop failed questions or tune on them.

```bash
part=heldout
inputs=(--part "$part" --split splits.json --config config.json
        --config-sha256 "$CONFIG_HASH" --questions questions.json
        --corpus corpus.json --binary build-egpm/egpm_graph_native
        --predictions "$part.jsonl")
python3 "$gate" freeze "${inputs[@]}" --out "$part.freeze.json"
```

Escrow the printed digest as FREEZE_HASH with the independent scorer before
releasing any labels. Scoring replays provenance and decision paths against
the corpus, the reopened native graph and the Python reference. Only then
does it load separately pinned authoritative gold JSONL with `id` and a
nonempty `aliases` string array for each question in this split.

```bash
python3 "$gate" analyse "${inputs[@]}" --manifest "$part.freeze.json" \
  --manifest-sha256 "$FREEZE_HASH" --gold "$part.gold.jsonl" \
  --gold-sha256 "$GOLD_HASH" --out "$part.result.json"
```

Preserve negative results. Repeat only after separate authorization for
confirmation, rebuilding the inputs array with the new part and fresh
per-split files. Require the same configuration digest across both runs.
The reported statistical gate applies to one split only. The original
independent adjudication, verifier-only controls, matched budgets, receipt
checks and both registered statistical passes remain mandatory for claims.

## Protocol boundaries

The transfer framework supplies strict JSON and ID handling and cost checks.
EGPM retains its own normalized word tokens, textual abstentions, three primary
arms, fixed bootstrap and Holm family. For example, EGPM distinguishes
"The UK" from "UK". Transfer removes articles and uses JSON null for abstention.
Do not mix scores, aliases or arm labels between the protocols. Neither digest
checking nor native replay independently verifies model truth or reviewer identity.

Development uses the verified llama.cpp b6500 archive and Ubuntu binary,
pinned Hugging Face revisions and recorded quantization inputs. Rebuilding
quantized weights can vary by platform. Recheck the recorded hashes before
comparison. An unavailable upstream service, artifact expiry or setup failure
is an infrastructure result. Preserve it separately from a scientific failure.
