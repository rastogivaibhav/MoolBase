# How to keep an agent's answer correct when its evidence changes

Agent memory keeps returning a preference the user changed. Three alerts from one monitor look like three confirmations. An incident assistant still blames an attack after the evidence has moved on. These are bookkeeping problems before they are model problems.

This page shows the four records you need, a runnable version in SQLite, and where MoolBase fits.

## A real case

On 18 November 2025 Cloudflare first suspected an attack. Its [published report](https://blog.cloudflare.com/18-november-2025-outage/) identifies a Bot Management configuration failure. Mapping that report into observations gives a useful test:

| What has to happen | Why |
| --- | --- |
| Early, unverified suspicions never decide the answer | A guess is not a finding |
| Five statements from one report count as one source | Repetition is not corroboration |
| Evidence against the attack removes that explanation | Support alone cannot express "ruled out" |
| Withdrawn suspicions stay on record | Someone will ask what was believed, and why |

The mapping was written by hand after the cause was known. It tests how corrections are stored and shown. It says nothing about finding a root cause. The same mapping can be [replayed in MoolBase in the browser](https://moolbase.rasvai.com/REAL_INCIDENT.html).

## Do it with SQLite

Keep four things per observation: which answer it concerns, whether it is for or against, which source it came from, and what retired it. Run the [recipe](../examples/recipes/revisable_answer.py) with Python 3.10 or newer and no packages:

```sh
python3 examples/recipes/revisable_answer.py
```

Replaying the report ends on the configuration failure with **one** independent source. The two withdrawn suspicions never counted, because they were unverified. Two further records, invented for this example and marked as such, show the answer changing: a verified counter-test reopens the question, and withdrawing that test restores the answer. Every retired record is still listed. For an application with one clear rule for choosing an answer, this may be all you need. SQLite gives you transactions and constraints, and the rule is yours to read.

## When to evaluate MoolBase instead

MoolBase adds a reasoning runtime over stored evidence: competing explanations with support and opposition, a `contested` state, a bundle hash, and a receipt for each decision. Consider it when you would otherwise write and maintain that logic yourself. It does not read prose, authenticate sources or decide what counts as independent. It is a developer preview.

- [Run the three published workloads](DEVELOPER_QUICKSTART.md): incident, corrected preference, conflicting supplier reports.
- [Choose between SQLite, PostgreSQL with pgvector and MoolBase](CHOOSING_A_DATABASE.md).
- [Current capabilities and limits](CAPABILITIES.md).
