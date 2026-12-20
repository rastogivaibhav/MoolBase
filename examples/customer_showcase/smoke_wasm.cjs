// Run with node smoke_wasm.cjs /absolute/path/to/output
const path = require("node:path");
const fs = require("node:fs");
const dir = path.resolve(process.argv[2]);
const create = require(path.join(dir, "moolbase.js"));
create({ wasmBinary: fs.readFileSync(path.join(dir, "moolbase.wasm")) }).then(module => {
  function call(name, ...args) {
    const result = JSON.parse(module.ccall(name, "string", args.map(x => typeof x), args));
    if (!result.ok) throw Error(JSON.stringify(result));
    return result;
  }
  call("demo_reset", "alpha", "beta");
  const added = call("demo_add", "one", "sample", "group", 0, "support", 1, "");
  const reopened = call("demo_reopen");
  // Evaluation advances priorState. Compare persisted evidence and the decision.
  const assert = require("node:assert/strict");
  assert.equal(added.evidence.length, 1);
  for (const key of ["snapshot", "answer", "status", "targets", "evidence", "bundleHash"]) {
    assert.deepEqual(reopened[key], added[key], key);
  }
  console.log("WASM reset, add and reopen passed");
}).catch(error => { console.error(error); process.exitCode = 1; });
