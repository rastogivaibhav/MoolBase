# EGPM research adapters

The default library excludes these adapters. The research suite builds on master
`99f1b9d`, including the independent transfer evaluator. The [gate ledger](GATE_LEDGER.md)
records historical development results, including failed and pending gates.
Engineering acceptance provides no evidence of model superiority.

## Execution profiles

1. **Offline smoke.** Run the commands below. CTest uses synthetic inputs, temporary
   databases, native graph reopen and Python path parity. No weights or corpus are needed.
2. **Integration.** Run `python3 evaluation/transfer/acceptance.py --profile egpm --out /tmp/egpm-accept`
   from a clean full checkout with a fresh output path. This runs the ordinary database
   contracts plus EGPM cases and the installed consumer. Cognition remains off.
3. **Development.** Manually select one historical stage in the EGPM development
   replay workflow. The fourteen stage definitions are reusable jobs. Review compute,
   licenses, model sizes and available upstream artifacts before launching.
   Model downloads and inference are excluded from pull-request CI.
4. **Qualification.** A reviewer must authorize each sealed split separately.
   Run the [offline procedure](QUALIFICATION.md) in the reviewer's controlled
   workspace. Do not upload gold labels to Actions or substitute development reports.

```sh
cmake -S . -B build-egpm -DCMAKE_BUILD_TYPE=Release -DGRAPHENEDB_BUILD_TESTS=ON -DGRAPHENEDB_BUILD_EGPM=ON
cmake --build build-egpm --target egpm_graph_native egpm_dense_native -j2
ctest --test-dir build-egpm -L egpm --no-tests=error --output-on-failure
```

## EGPM-01 native retrieval diagnostic

The manual EGPM-01 diagnostic compares BM25 and the MoolBase HTTP vector retrieval endpoint on the first 40 MuSiQue validation rows using the MeMo authors' distractor manifest. It records matching IDs, gold passage IDs, ranked document IDs and input hashes. No answers or gold evidence flags enter the ranking function or database text. Development downloads check the dataset revision and manifest digest and record page hashes. Qualification requires independent sealed corpus and population verification.

Run the command in .github/workflows/egpm01-native.yml. The native lifecycle smoke separately tests the real engine; it does not measure natural-language answer accuracy. The vector endpoint uses the server's own embedding path; it is not the complete evidence-reasoning arm C. No score should be called MeMo accuracy or hybrid accuracy.

## Model phase

Authors' MuSiQue memory checkpoint: https://huggingface.co/Glow-AI/QWEN2.5-14b_instruct-MSQ1000_step1-5_with_N_neg_batchsize256_best_epoch

Original evaluation: https://github.com/arunv3rma/MeMo/tree/main/evaluation_pipeline/structured_multi_turn

Reuse the original checkpoint and the structured evaluator, retaining its question IDs, frozen executive, judge, temperatures and runs. For arm D, verify recalled candidate claims against the same corpus, ingest externally determined support/refutation into the MoolBase runtime and retain receipts. Do not label retrieved claims verified without a semantic verifier. Arm A/C/D must share executive, evaluator and budget; include closed-book, oracle, and retrieval-plus-verifier controls. Record model hashes, per-question predictions, errors and costs. GPU and judge access are not supplied by this CPU workflow.
