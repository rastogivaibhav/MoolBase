#include "ontology_cases.hpp"

int main() {
  using namespace ontology_cases;
  // Historical best available rejection policy. It has no external ID fields.
  const int gaps = run([](GrapheneDB& db, const RelationOntology& ontology,
                          const std::string&, const std::vector<Row>& rows) {
    GenericIngestOptions options;
    options.reject_unknown_relations = true;
    std::vector<GenericRelationRecord> facts;
    for (const auto& row : rows) facts.push_back(row.fact);
    GenericIngestResult result;
    return GenericRelationIngestor().ingest(db,facts,ontology,options,&result);
  });
  std::cout << "gaps\t" << gaps << '\n';
}
