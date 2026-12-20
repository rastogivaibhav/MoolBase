"""EGPM preregistered split and paired analysis; no model calls or score tuning."""
import argparse, collections, hashlib, json, math, random, re, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "evaluation" / "transfer"))
import score as transfer
from provenance_audit import audit_arm
from graph_adapter import decide, native_paths, python_paths
from staged_graph import valid_plan

MANIFEST = '0508c3dac842757eb7cd3249b3c1e64b214f6f6a93441945dc4c9e95037c9dfa'
POPULATION = 'ab03723d9fc5175ecf3f89a647cb5142e279f059e4bc4a85c30f367f81c6c7d2'
DEVELOPMENT = frozenset('2hop__252311_366220 2hop__207476_625987 2hop__390947_232243 2hop__354635_174222 2hop__166824_185403 2hop__683835_709167 2hop__569582_304416 2hop__821197_368148'.split())
DIGESTS = {
    "heldout": "bfd9128ccc4f3710f120dca89ece26c6c6855de59ad325afc92c3d1f964a1635",
    "confirmation": "b9eb44a589e3befcb8d90375e504f2826bb23c74bea95b205742a7a8604ff4f9",
}
QUOTA = {"2hop": 51, "3hop1": 25, "3hop2": 7, "4hop1": 11, "4hop2": 3, "4hop3": 3}
SEED = 'EGPM06-v1-frozen-20261126'
PRIMARY = 'D_active_graph'
BASELINES = ('D_active_matched_text', 'B_memo')
hash_ids = transfer.ids_digest

def check_split(frozen):
    if (frozen["seed"] != SEED or frozen["manifest"] != MANIFEST or
            frozen["population"] != POPULATION or frozen["quota"] != QUOTA or
            frozen["development"] != sorted(DEVELOPMENT)):
        raise ValueError("unregistered benchmark")
    seen = set(DEVELOPMENT)
    for part, digest in DIGESTS.items():
        ids = frozen[part]
        if (len(ids) != 100 or ids != sorted(set(ids)) or seen.intersection(ids)
                or collections.Counter(i.split("__")[0] for i in ids) != QUOTA
                or frozen[part+"_sha256"] != digest or hash_ids(ids) != digest):
            raise ValueError("unregistered split: " + part)
        seen.update(ids)
    return frozen

def split(report):
    ids=[r['id'] for r in report['records']]
    if report['manifest']['manifest_sha256']!=MANIFEST or len(ids)!=1000 or len(set(ids))!=1000 or hash_ids(ids)!=POPULATION or not DEVELOPMENT.issubset(ids):
        raise ValueError('wrong benchmark population')
    strata=collections.defaultdict(list)
    for i in set(ids)-DEVELOPMENT:strata[i.split('__')[0]].append(i)
    quota={k:len(v)*100//992 for k,v in strata.items()}
    for k in sorted(strata,key=lambda k:(-(len(strata[k])*100%992),k))[:100-sum(quota.values())]:quota[k]+=1
    h=[];c=[]
    for k,v in sorted(strata.items()):
        v=sorted(v,key=lambda i:(hashlib.sha256((SEED+'|'+i).encode()).hexdigest(),i));n=quota[k]
        h+=v[:n];c+=v[n:2*n]
    if len(h)!=100 or len(c)!=100 or set(h)&set(c) or (set(h)|set(c))&DEVELOPMENT:raise ValueError('invalid split')
    return check_split(dict(seed=SEED,manifest=MANIFEST,population=POPULATION,development=sorted(DEVELOPMENT),heldout=sorted(h),confirmation=sorted(c),quota=quota,heldout_sha256=hash_ids(h),confirmation_sha256=hash_ids(c)))
def norm(s):return ' '.join(re.findall(r'\w+',s.casefold()))
def is_abstain(s):return norm(s) in ('','no answer','i don t know','i do not know')
def correct(s,aliases):return not is_abstain(s) and norm(s) in {norm(a) for a in aliases}
def f1(s,aliases):
    if is_abstain(s):return 0.
    a=norm(s).split();x=collections.Counter(a)
    return max((2*sum((x&collections.Counter(norm(t).split())).values())/(len(a)+len(norm(t).split())) for t in aliases if a),default=0.)
def paired(diff,strata,seed=20261126,reps=10000):
    if len(diff)!=len(strata) or not diff:raise ValueError('invalid pairs')
    wins=diff.count(1);losses=diff.count(-1);n=wins+losses
    p=sum(math.comb(n,k) for k in range(wins,n+1))/2**n if n else 1.
    groups=collections.defaultdict(list)
    for d,s in zip(diff,strata):groups[s].append(d)
    rng=random.Random(seed);samples=[]
    for _ in range(reps):samples.append(sum(sum(rng.choices(g,k=len(g))) for g in groups.values())/len(diff))
    samples.sort();return dict(delta=sum(diff)/len(diff),wins=wins,losses=losses,p_one_sided=p,ci95=[samples[int(.025*reps)],samples[min(reps-1,int(.975*reps))]])
def _statistics(by, ids, gold, part):
    arms=(PRIMARY,)+BASELINES;summary={};flags={}
    for a in arms:
        vals=[by[i]['predictions'][a] for i in ids];labels=[gold[i]['aliases'] for i in ids]
        flags[a]=[int(correct(v,l)) for v,l in zip(vals,labels)]
        summary[a]=dict(n=len(ids),accuracy=sum(flags[a])/len(ids),mean_f1=sum(f1(v,l) for v,l in zip(vals,labels))/len(ids),coverage=sum(not is_abstain(v) for v in vals)/len(ids),wrong_answer_rate=sum(not is_abstain(v) and not c for v,c in zip(vals,flags[a]))/len(ids))
        covered=sum(not is_abstain(v) for v in vals)
        summary[a]['selective_accuracy']=sum(flags[a])/covered if covered else None
    comparisons={a:paired([x-y for x,y in zip(flags[PRIMARY],flags[a])],[i.split('__')[0] for i in ids]) for a in BASELINES}
    running=0.
    for j,a in enumerate(sorted(comparisons,key=lambda a:comparisons[a]['p_one_sided'])):
        running=max(running,min(1.,(len(BASELINES)-j)*comparisons[a]['p_one_sided']));comparisons[a]['p_holm']=running
    passed=all(v['delta']>0 and v['ci95'][0]>0 and v['p_holm']<.05 for v in comparisons.values())
    return dict(part=part,primary=PRIMARY,arms=summary,comparisons=comparisons,statistical_gate=passed)

def verify_graph(row, corpus, binary):
    graph, plan = row["graph"], row["plan"]
    if not valid_plan(plan, row["question"]):
        raise ValueError("missing or unanchored plan")
    names, edges = graph["names"], graph["edges"]
    docs = graph["retrieved"]
    if (not names or names[0] != plan["anchor"] or not docs or not set(docs) <= corpus.keys()
            or len(set(map(norm, names))) != len(names) or not all(map(norm, names))
            or len(set(docs)) != len(docs)
            or not graph["spans"] or graph["answer"] != row["predictions"][PRIMARY]
            or len(names) > 1000 or len(edges) > 2000):
        raise ValueError("incomplete or mismatched graph evidence")
    audit = audit_arm(graph, plan, corpus)
    if not audit["ok"]:
        raise ValueError("provenance audit failed: " + str(audit["errors"][:3]))
    hops = len(plan["relations"])
    paths = native_paths(binary, names, edges, hops)
    if paths != python_paths(edges, hops):
        raise ValueError("native path replay differs from reference")
    for key, expected in decide(names, paths).items():
        if graph[key] != expected:
            raise ValueError("inconsistent decision: " + key)
    return audit


def verified_json(path, expected):
    raw = Path(path).read_bytes()
    if transfer.sha(raw) != expected:
        raise ValueError("frozen file changed: " + str(path))
    return transfer.decode(raw)


def freeze(args):
    frozen = check_split(transfer.decode(args.split.read_bytes()))
    config = verified_json(args.config, args.config_sha256)
    for field in ("corpus", "dataset", "tokenizer", "model", "quantization",
                  "decoding", "budgets", "native_binary", "questions"):
        transfer.require_digest(config[field + "_sha256"])
    if not re.fullmatch("[0-9a-f]{40}", config["source_commit"]):
        raise ValueError("missing pipeline revision")
    if transfer.sha(args.binary.read_bytes()) != config["native_binary_sha256"]:
        raise ValueError("unregistered native binary")
    corpus = verified_json(args.corpus, config["corpus_sha256"])
    questions = verified_json(args.questions, config["questions_sha256"])
    if (len(corpus) != 5296 or not all(isinstance(v, str) and v for v in corpus.values())
            or not all(isinstance(v, str) and v for v in questions.values())
            or len(questions) != 1000 or hash_ids(questions) != POPULATION):
        raise ValueError("incomplete corpus or population")
    records, digest = transfer.read_rows(args.predictions)
    if sorted(records) != frozen[args.part]:
        raise ValueError("unexpected prediction population")
    audits = {}
    for qid, row in records.items():
        if (set(row) != {"id", "question", "predictions", "plan", "graph", "costs"}
                or row["question"] != questions[qid] or set(row["predictions"]) != {PRIMARY, *BASELINES}
                or set(row["costs"]) != {PRIMARY, *BASELINES}):
            raise ValueError("unexpected prediction fields, question or arms")
        for arm, answer in row["predictions"].items():
            if not isinstance(answer, str) or not answer.strip():
                raise ValueError("use explicit EGPM abstentions")
            costs = row["costs"][arm]
            if set(costs) != set(transfer.COSTS):
                raise ValueError("missing cost metadata")
            # Share cost validation only. EGPM preserves its registered text normalization.
            transfer.validate_pred({qid: dict(costs, answer=None)}, {qid: None})
        audits[qid] = verify_graph(row, corpus, args.binary)
    manifest = dict(version="egpm06-v1", part=args.part, ids_sha256=DIGESTS[args.part],
                    config_sha256=args.config_sha256, predictions_sha256=digest, audits=audits)
    return records, manifest


def analyse(args):
    manifest = verified_json(args.manifest, args.manifest_sha256)
    records, replayed = freeze(args)
    if replayed != manifest:
        raise ValueError("prediction freeze or provenance replay mismatch")
    # The scorer is the first stage permitted to open the authoritative labels.
    gold, digest = transfer.read_rows(args.gold)
    if digest != args.gold_sha256 or records.keys() != gold.keys():
        raise ValueError("gold digest or population mismatch")
    for item in gold.values():
        labels = item["aliases"]
        if not isinstance(labels, list) or not labels or any(
                not isinstance(v, str) or is_abstain(v) for v in labels):
            raise ValueError("invalid authoritative aliases")
    result = _statistics(records, sorted(records), gold, args.part)
    result.update(gold_sha256=digest, manifest_sha256=args.manifest_sha256,
                  config_sha256=args.config_sha256, provenance_replayed=True,
                  scope="paired statistics only; independent semantic and scientific review required")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="cmd", required=True)
    generate = commands.add_parser("split")
    generate.add_argument("retrieval_report", type=Path)
    generate.add_argument("out", type=Path)
    for command in ("freeze", "analyse"):
        p = commands.add_parser(command)
        p.add_argument("--part", choices=DIGESTS, required=True)
        for name in ("split", "predictions", "config", "questions", "corpus", "binary", "out"):
            p.add_argument("--" + name, type=Path, required=True)
        p.add_argument("--config-sha256", required=True)
        if command == "analyse":
            for name in ("manifest", "gold"):
                p.add_argument("--" + name, type=Path, required=True)
                p.add_argument("--" + name + "-sha256", required=True)
    args = parser.parse_args()
    if args.cmd == "split":
        result = split(transfer.decode(args.retrieval_report.read_bytes()))
    elif args.cmd == "freeze":
        _, result = freeze(args)
    else:
        result = analyse(args)
    raw = (json.dumps(result, indent=2, sort_keys=True, allow_nan=False) + "\n").encode()
    with args.out.open("xb") as stream:
        stream.write(raw)
    print(transfer.sha(raw))


if __name__ == "__main__":
    main()
