#include "ontology_measurement_fixture.hpp"
#include <algorithm>
using namespace domains;
using namespace std::chrono_literals;

static std::shared_ptr<const AuditResult> await_audit(GrapheneDB& db) {
  const auto deadline = std::chrono::steady_clock::now()+60s;
  while (std::chrono::steady_clock::now() < deadline) {
    if (auto r = db.audit_result()) return r;
    require(db.cognition_status().state != CognitiveBackgroundState::Failed,"worker failure");
    std::this_thread::sleep_for(5ms);
  }
  throw std::runtime_error("audit timeout");
}

int main(int argc,char** argv) {
  require(argc == 2,"fixture required");
  const auto root = fs::temp_directory_path() /
      ("audit-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  require(fs::create_directory(root),"temporary directory collision");
  GrapheneDB db;
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  size_t fit = 0, checked = 0, refuted = 0, mistakes = 0, exception_checks = 0;
  for (int run = 1; run <= 21; ++run) {
    const auto path = root/std::to_string(run);
    check(db.open(path,opts));
    MeasurementFixture f(argv[1]);
    f.open_scope(db);
    const int k = run <= 11 ? run : 2;
    const int exception = run <= 11 ? -1 : run-10;
    f.load(db,k,exception);
    const auto snap = db.snapshot();
    AdaptiveRequest q{f.q,4};
    const auto base = MeasurementProbe::evaluate(db,q);
    require(base.state == ProbeState::Selected,"baseline selection");
    auto truth = [&](const Trial& t) {
      return f.truth(t,k) && static_cast<int>(f.pair(t).first) != exception;
    };
    size_t errors = 0;
    for (const auto& t : base.positive) if (!truth(t)) ++errors;
    for (const auto& t : base.negative) if (truth(t)) ++errors;
    check(db.start_audited_measurements(q,20,5));
    require(!db.start_measurements(q) && !db.probe_result(),"mode conflict");
    auto report = await_audit(db);
    const auto& d = report->decision;
    require(d.snapshot == snap && db.snapshot() == snap && d.answer_edges == base.answer_edges &&
            MeasurementAudit::replay(db,q,*report),"snapshot or replay");
    require(d.answer_edges.size()/2 + report->checks.size() == 55,"audit coverage");
    Links seen;
    size_t mismatches = 0;
    for (const auto& c : report->checks) {
      require(c.observed && *c.observed == truth(c.path) && c.edges.size() == 2 &&
              seen.insert(f.pair(c.path)).second,"wrong or duplicate audit");
      if (c.predicted != *c.observed) ++mismatches;
    }
    require(errors == mismatches,"missed error");
    if (exception < 0) {
      require(!errors && d == base,"valid batch rejected");
      fit += d.answer_edges.size()/2;
      checked += report->checks.size();
    } else {
      require(errors && d.state == ProbeState::Inconsistent && d.positive.empty() &&
              d.negative.empty() && d.cutoffs.empty(),"unsafe release");
      ++refuted;
      mistakes += errors;
      exception_checks += report->checks.size();
    }
    auto forged = *report;
    forged.checks.front().edges.clear();
    require(!MeasurementAudit::replay(db,q,forged),"altered measurement witness");
    auto tiny = q;
    tiny.input.answers.max_checks = 84;
    auto limited = MeasurementAudit::evaluate(db,tiny);
    require(limited.decision.state == ProbeState::Exhausted && limited.checks.empty() &&
            limited.decision.positive.empty() && limited.decision.negative.empty(),"partial audit");
    if (run == 2) {
      check(db.close());
      check(db.open(path,opts));
      require(MeasurementAudit::replay(db,q,*report),"restart drift");
      check(db.start_audited_measurements(q,20,5));
      require(*await_audit(db) == *report,"restart worker drift");
      auto unused = std::find_if(report->checks.begin(),report->checks.end(),[&](const auto& c) {
        return std::find(d.answer_edges.begin(),d.answer_edges.end(),c.edges.front())
               == d.answer_edges.end();
      });
      require(unused != report->checks.end(),"no unqueried window");
      check(db.delete_node(db.get_edge(unused->edges.front())->to));
      auto partial = await_audit(db);
      require(partial->decision.state == ProbeState::NeedEvidence &&
              partial->decision.question && partial->decision.positive.empty() &&
              partial->decision.negative.empty() && !MeasurementAudit::replay(db,q,*report),
              "missing evidence released");
    }
    check(db.close());
    require(!db.audit_result(),"leaked report");
  }
  require(fit == 39 && checked == 566 && refuted == 10,"aggregate drift");
  std::cout << "fit=" << fit << " checked=" << checked << " blocked=" << refuted
            << " baseline_errors=" << mistakes << " exception_checks=" << exception_checks << '\n';
  fs::remove_all(root);
}
