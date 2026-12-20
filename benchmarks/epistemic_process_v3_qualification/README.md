# V3 synthetic evaluator qualification

Run from the repository root with Python 3.11 or later and assertions enabled.

```bash
python3 -B benchmarks/epistemic_process_v3_qualification/qualify.py
```

This recovers the evaluator candidate from `47ebf77` for synthetic testing.
The twelve invented episodes cover five configurations each. The five-way
matrix includes two synthetic controls in addition to the three configurations
used by the [Cycle 5 campaign](../epistemic_process_v3/CYCLE_05_BLIND_UNSCORED_REPORT.md).
The runner accepts no campaign inputs. CI checks out only this directory,
the Cycle 5 validator, the statistics plan and the claim gate code and definitions.

Tests exercise complete task/configuration pairing, time-ordered evidence,
native transitions, recovery fields, incorrect commitments, missing denominators,
paired statistics and the inputs of all ten claim gates. Synthetic outputs are
constructed to exercise known cases. They provide no model or database
performance evidence. The original task file, blind traces and candidate
outcomes are outside this qualification.

Passing these tests does not freeze a production evaluator or authorize scoring.
Any future campaign would need separate review of its actual input schema,
controls, eligibility, multiplicity and score authorization.
