cmake_minimum_required(VERSION 3.16)
project(GrapheneDB VERSION 0.6.0 LANGUAGES C CXX)

# GrapheneDB top-level build. The established storage/server build remains in
# cmake/GrapheneDBBase.cmake; this layer materialises the complete experimental
# HypoKosh runtime and its direct validation targets.
include(${CMAKE_CURRENT_LIST_DIR}/cmake/GrapheneDBBase.cmake)

option(GRAPHENEDB_ENABLE_COGNITION "Enable experimental native cognition" OFF)
if(GRAPHENEDB_ENABLE_COGNITION)
  target_sources(graphenedb PRIVATE src/ontology_induction.cpp)
  target_sources(graphenedb PRIVATE src/ontology_probe.cpp)
  target_sources(graphenedb PRIVATE src/ontology_alignment.cpp)
  target_sources(graphenedb PRIVATE src/ontology_paths.cpp)
  target_sources(graphenedb PRIVATE src/ontology_memory.cpp)
  target_sources(graphenedb PRIVATE src/ontology_idle.cpp)
  target_sources(graphenedb PRIVATE src/ontology_challenge.cpp)
  target_sources(graphenedb PRIVATE src/ontology_discovery.cpp)
  target_sources(graphenedb PRIVATE src/cognitive.cpp src/ontology_registry.cpp src/semantic_deduction.cpp)
  target_compile_definitions(graphenedb PUBLIC GRAPHENEDB_ENABLE_COGNITION=1)
endif()

target_sources(graphenedb PRIVATE
  src/entity_resolution.cpp
  src/epistemic_receipt.cpp
  src/epistemic_control.cpp
  src/escape.cpp
  src/fiber_bundle.cpp
  src/generic_relation.cpp
  src/hypokosh_runtime.cpp
  src/model_world.cpp
  src/path_verifier.cpp
  src/relation_ontology.cpp
  src/self_healing.cpp
  src/stability_critic.cpp
)

# The retained stress harness uses GCC's popcount spelling. Force-include a
# typed compatibility shim on MSVC without altering production code or
# weakening the stress assertion.
if(MSVC AND TARGET graphenedb_rc_stress_tests)
  target_compile_options(
    graphenedb_rc_stress_tests
    PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/tests/msvc_compat.hpp")
endif()

if(NOT GRAPHENEDB_BUILD_FUZZERS)
  add_executable(graphenedb_epistemic_process_runtime_runner_v3_cycle5
                 tools/epistemic_process_runtime_runner_v3_cycle5.cpp)
  target_link_libraries(graphenedb_epistemic_process_runtime_runner_v3_cycle5 PRIVATE graphenedb)
endif()

if(GRAPHENEDB_BUILD_TESTS AND GRAPHENEDB_ENABLE_COGNITION)
  add_executable(graphenedb_memory_ontology_tests bench/ontology_memory.cpp)
  target_link_libraries(graphenedb_memory_ontology_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_memory_ontology_tests COMMAND graphenedb_memory_ontology_tests
           "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_transfer.txt"
           "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_history.txt")
  set_tests_properties(graphenedb_memory_ontology_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  add_executable(graphenedb_transfer_tests bench/ontology_transfer.cpp)
  target_link_libraries(graphenedb_transfer_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_transfer_tests COMMAND graphenedb_transfer_tests
           "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_transfer.txt")
  set_tests_properties(graphenedb_transfer_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  add_executable(graphenedb_paths_tests bench/ontology_paths.cpp)
  target_link_libraries(graphenedb_paths_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_paths_tests COMMAND graphenedb_paths_tests
           "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_transfer.txt" "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_history.txt")
  set_tests_properties(graphenedb_paths_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  add_executable(graphenedb_alignment_tests bench/ontology_alignment.cpp)
  target_link_libraries(graphenedb_alignment_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_alignment_tests COMMAND graphenedb_alignment_tests
           "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_transfer.txt")
  set_tests_properties(graphenedb_alignment_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  add_executable(graphenedb_probe_tests bench/ontology_probe.cpp)
  target_link_libraries(graphenedb_probe_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_probe_tests COMMAND graphenedb_probe_tests
           "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_transfer.txt")
  set_tests_properties(graphenedb_probe_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  add_executable(graphenedb_adaptive_tests bench/ontology_adaptive.cpp)
  target_link_libraries(graphenedb_adaptive_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_adaptive_tests COMMAND graphenedb_adaptive_tests
           "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_transfer.txt")
  set_tests_properties(graphenedb_adaptive_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  add_executable(graphenedb_measurements_tests bench/ontology_measurements.cpp)
  target_link_libraries(graphenedb_measurements_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_measurements_tests COMMAND graphenedb_measurements_tests
           "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_transfer.txt")
  set_tests_properties(graphenedb_measurements_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  add_executable(graphenedb_audit_measurements_tests bench/ontology_audit_measurements.cpp)
  target_link_libraries(graphenedb_audit_measurements_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_audit_measurements_tests COMMAND graphenedb_audit_measurements_tests
           "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_transfer.txt")
  set_tests_properties(graphenedb_audit_measurements_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  add_executable(graphenedb_mixed_driver bench/induction_mixed.cpp)
  target_link_libraries(graphenedb_mixed_driver PRIVATE graphenedb)
  add_executable(graphenedb_scale_driver bench/induction_scale.cpp)
  add_executable(graphenedb_reuse_tests bench/induction_reuse.cpp)
  target_link_libraries(graphenedb_reuse_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_reuse_tests COMMAND graphenedb_reuse_tests)
  set_tests_properties(graphenedb_reuse_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  target_link_libraries(graphenedb_scale_driver PRIVATE graphenedb)
  add_executable(graphenedb_table_driver bench/induction_transfer.cpp)
  target_link_libraries(graphenedb_table_driver PRIVATE graphenedb)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME graphenedb_routing_tests COMMAND ${Python3_EXECUTABLE} -B
             "${CMAKE_CURRENT_SOURCE_DIR}/scripts/induction_routing.py" $<TARGET_FILE:graphenedb_table_driver>)
    set_tests_properties(graphenedb_routing_tests PROPERTIES LABELS "experimental;cognition;benchmark")
    add_test(NAME graphenedb_scale_tests COMMAND ${Python3_EXECUTABLE} -B
             "${CMAKE_CURRENT_SOURCE_DIR}/scripts/induction_scale.py" $<TARGET_FILE:graphenedb_scale_driver>)
    set_tests_properties(graphenedb_scale_tests PROPERTIES LABELS "experimental;cognition;benchmark")
    add_test(NAME graphenedb_dated_tests COMMAND ${Python3_EXECUTABLE} -B
             "${CMAKE_CURRENT_SOURCE_DIR}/scripts/induction_dated.py" $<TARGET_FILE:graphenedb_table_driver>)
    set_tests_properties(graphenedb_dated_tests PROPERTIES LABELS "experimental;cognition;benchmark")
    add_test(NAME graphenedb_corroboration_tests COMMAND ${Python3_EXECUTABLE} -B
             "${CMAKE_CURRENT_SOURCE_DIR}/scripts/induction_corroboration.py" $<TARGET_FILE:graphenedb_table_driver>)
    set_tests_properties(graphenedb_corroboration_tests PROPERTIES LABELS "experimental;cognition;benchmark")
    add_test(NAME graphenedb_mixed_tests COMMAND ${Python3_EXECUTABLE} -B
             "${CMAKE_CURRENT_SOURCE_DIR}/scripts/induction_mixed.py" $<TARGET_FILE:graphenedb_mixed_driver>)
    set_tests_properties(graphenedb_mixed_tests PROPERTIES LABELS "experimental;cognition;benchmark")
    add_test(NAME graphenedb_comparison_tests COMMAND ${Python3_EXECUTABLE} -B
             "${CMAKE_CURRENT_SOURCE_DIR}/scripts/induction_comparison.py" $<TARGET_FILE:graphenedb_table_driver> --offline)
    set_tests_properties(graphenedb_comparison_tests PROPERTIES LABELS "experimental;cognition;benchmark")
    add_test(NAME graphenedb_table_tests COMMAND ${Python3_EXECUTABLE} -B
             "${CMAKE_CURRENT_SOURCE_DIR}/scripts/induction_tables.py" $<TARGET_FILE:graphenedb_table_driver>)
    set_tests_properties(graphenedb_table_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  endif()
  add_executable(graphenedb_induction_tests bench/ontology_induction.cpp)
  add_executable(graphenedb_idle_induction_tests bench/idle_induction.cpp)
  target_link_libraries(graphenedb_idle_induction_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_idle_induction_tests COMMAND graphenedb_idle_induction_tests)
  set_tests_properties(graphenedb_idle_induction_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  target_link_libraries(graphenedb_induction_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_induction_tests COMMAND graphenedb_induction_tests)
  set_tests_properties(graphenedb_induction_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  add_executable(graphenedb_history_tests bench/ontology_history.cpp)
  target_link_libraries(graphenedb_history_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_history_tests COMMAND graphenedb_history_tests
           "${CMAKE_CURRENT_SOURCE_DIR}/bench/ontology_history.txt")
  set_tests_properties(graphenedb_history_tests PROPERTIES LABELS "experimental;cognition;benchmark")
  add_executable(graphenedb_idle_ontology_tests tests/test_idle_ontology.cpp)
  target_link_libraries(graphenedb_idle_ontology_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_idle_ontology_tests COMMAND graphenedb_idle_ontology_tests)
  add_executable(graphenedb_challenge_tests tests/test_challenge.cpp)
  target_link_libraries(graphenedb_challenge_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_challenge_tests COMMAND graphenedb_challenge_tests)
  add_executable(graphenedb_discovery_tests tests/test_discovery.cpp)
  target_link_libraries(graphenedb_discovery_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_discovery_tests COMMAND graphenedb_discovery_tests)
  add_executable(graphenedb_semantic_tests tests/test_semantic.cpp)
  target_link_libraries(graphenedb_semantic_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_semantic_tests COMMAND graphenedb_semantic_tests)
  add_executable(graphenedb_registry_tests tests/test_registry.cpp)
  target_link_libraries(graphenedb_registry_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_registry_tests COMMAND graphenedb_registry_tests)
  add_executable(graphenedb_scoped_deduction_tests tests/test_scoped_deduction.cpp)
  target_link_libraries(graphenedb_scoped_deduction_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_scoped_deduction_tests COMMAND graphenedb_scoped_deduction_tests)
  set_tests_properties(graphenedb_scoped_deduction_tests PROPERTIES LABELS "experimental;cognition")

  add_executable(graphenedb_cognitive_sealed_background_tests tests/test_cognitive_sealed_background.cpp)
  target_link_libraries(graphenedb_cognitive_sealed_background_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognitive_sealed_background_tests COMMAND graphenedb_cognitive_sealed_background_tests)
  set_tests_properties(graphenedb_cognitive_sealed_background_tests PROPERTIES TIMEOUT 45 LABELS "experimental;cognition;concurrency;benchmark")

  add_executable(graphenedb_cognitive_comparative_fixture tools/cognitive_comparative_fixture.cpp)
  target_link_libraries(graphenedb_cognitive_comparative_fixture PRIVATE graphenedb)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME graphenedb_cognitive_comparative_tests
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/cognitive_comparative_benchmark.py
        --fixture $<TARGET_FILE:graphenedb_cognitive_comparative_fixture> --mode native)
    set_tests_properties(graphenedb_cognitive_comparative_tests PROPERTIES TIMEOUT 90 LABELS "experimental;cognition;benchmark")
  endif()

  add_executable(graphenedb_cognitive_adaptive_coverage_tests tests/test_cognitive_adaptive_coverage.cpp)
  target_link_libraries(graphenedb_cognitive_adaptive_coverage_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognitive_adaptive_coverage_tests COMMAND graphenedb_cognitive_adaptive_coverage_tests)
  set_tests_properties(graphenedb_cognitive_adaptive_coverage_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition;benchmark")

  add_executable(graphenedb_cognitive_analogies_tests tests/test_cognitive_analogies.cpp)
  target_link_libraries(graphenedb_cognitive_analogies_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognitive_analogies_tests COMMAND graphenedb_cognitive_analogies_tests)
  set_tests_properties(graphenedb_cognitive_analogies_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition")

  add_executable(graphenedb_cognitive_teacher_tests tests/test_cognitive_teacher.cpp)
  target_link_libraries(graphenedb_cognitive_teacher_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognitive_teacher_tests COMMAND graphenedb_cognitive_teacher_tests)
  set_tests_properties(graphenedb_cognitive_teacher_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition;adversarial")

  add_executable(graphenedb_cognitive_blind_qualification_tests tests/test_cognitive_blind_qualification.cpp)
  target_link_libraries(graphenedb_cognitive_blind_qualification_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognitive_blind_qualification_tests COMMAND graphenedb_cognitive_blind_qualification_tests)
  set_tests_properties(graphenedb_cognitive_blind_qualification_tests PROPERTIES TIMEOUT 90 LABELS "experimental;cognition;benchmark")

  add_executable(graphenedb_cognitive_displacement_fixture tools/cognitive_displacement_fixture.cpp)
  target_link_libraries(graphenedb_cognitive_displacement_fixture PRIVATE graphenedb)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME graphenedb_cognitive_displacement_oracle_tests
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/cognitive_displacement_benchmark.py
        --fixture $<TARGET_FILE:graphenedb_cognitive_displacement_fixture> --mode oracle)
    set_tests_properties(graphenedb_cognitive_displacement_oracle_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition;benchmark")
  endif()

  add_executable(graphenedb_cognitive_sharing_tests tests/test_cognitive_sharing.cpp)
  target_link_libraries(graphenedb_cognitive_sharing_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognitive_sharing_tests COMMAND graphenedb_cognitive_sharing_tests)
  set_tests_properties(graphenedb_cognitive_sharing_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition")

  add_executable(graphenedb_cognitive_skills_tests tests/test_cognitive_skills.cpp)
  target_link_libraries(graphenedb_cognitive_skills_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognitive_skills_tests COMMAND graphenedb_cognitive_skills_tests)
  set_tests_properties(graphenedb_cognitive_skills_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition")

  add_executable(graphenedb_cognitive_abstractions_tests tests/test_cognitive_abstractions.cpp)
  target_link_libraries(graphenedb_cognitive_abstractions_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognitive_abstractions_tests COMMAND graphenedb_cognitive_abstractions_tests)
  set_tests_properties(graphenedb_cognitive_abstractions_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition")

  add_executable(graphenedb_cognitive_self_play_tests tests/test_cognitive_self_play.cpp)
  target_link_libraries(graphenedb_cognitive_self_play_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognitive_self_play_tests COMMAND graphenedb_cognitive_self_play_tests)
  set_tests_properties(graphenedb_cognitive_self_play_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition;adversarial")

  add_executable(graphenedb_cognitive_priorities_tests tests/test_cognitive_priorities.cpp)
  target_link_libraries(graphenedb_cognitive_priorities_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognitive_priorities_tests COMMAND graphenedb_cognitive_priorities_tests)
  set_tests_properties(graphenedb_cognitive_priorities_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition")

  add_executable(graphenedb_background_cognition_tests tests/test_background_cognition.cpp)
  target_link_libraries(graphenedb_background_cognition_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_background_cognition_tests COMMAND graphenedb_background_cognition_tests)
  set_tests_properties(graphenedb_background_cognition_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition;concurrency")

  add_executable(graphenedb_native_cognitive_cycle_tests tests/test_native_cognitive_cycle.cpp)
  target_link_libraries(graphenedb_native_cognitive_cycle_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_native_cognitive_cycle_tests COMMAND graphenedb_native_cognitive_cycle_tests)
  set_tests_properties(graphenedb_native_cognitive_cycle_tests PROPERTIES TIMEOUT 60 LABELS "experimental;cognition")

endif()

if(GRAPHENEDB_BUILD_TESTS)
  add_executable(graphenedb_cognition_boundary_tests tests/test_cognition_boundary.cpp)
  target_link_libraries(graphenedb_cognition_boundary_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_cognition_boundary_tests COMMAND graphenedb_cognition_boundary_tests)
  set_tests_properties(graphenedb_cognition_boundary_tests PROPERTIES TIMEOUT 45)

  add_executable(graphenedb_epistemic_process_runtime_runner
                 tools/epistemic_process_runtime_runner.cpp)
  target_link_libraries(graphenedb_epistemic_process_runtime_runner PRIVATE graphenedb)

  add_executable(graphenedb_epistemic_process_runtime_runner_v2_cycle4
                 tools/epistemic_process_runtime_runner_v2_cycle4.cpp)
  target_link_libraries(graphenedb_epistemic_process_runtime_runner_v2_cycle4 PRIVATE graphenedb)

  add_executable(graphenedb_epistemic_process_v3_cycle1_probe
                 tools/epistemic_process_v3_cycle1_probe.cpp)
  target_link_libraries(graphenedb_epistemic_process_v3_cycle1_probe PRIVATE graphenedb)

  add_executable(graphenedb_moolbase_monkey_v1
                 tests/test_moolbase_monkey_v1.cpp)
  target_link_libraries(graphenedb_moolbase_monkey_v1 PRIVATE graphenedb)
  add_test(NAME graphenedb_moolbase_monkey_v1
           COMMAND graphenedb_moolbase_monkey_v1
                   ${CMAKE_CURRENT_BINARY_DIR}/moolbase-monkey-v1-report.json)
  set_tests_properties(graphenedb_moolbase_monkey_v1
                       PROPERTIES TIMEOUT 180 LABELS "monkey;adversarial")

  add_executable(graphenedb_moolbase_multiseed_v1
                 tests/test_moolbase_multiseed_v1.cpp)
  target_link_libraries(graphenedb_moolbase_multiseed_v1 PRIVATE graphenedb)

  add_executable(graphenedb_moolbase_metamorphic_v1
                 tests/test_moolbase_metamorphic_v1.cpp)
  target_link_libraries(graphenedb_moolbase_metamorphic_v1 PRIVATE graphenedb)
  add_test(NAME graphenedb_moolbase_metamorphic_v1
           COMMAND graphenedb_moolbase_metamorphic_v1)
  set_tests_properties(graphenedb_moolbase_metamorphic_v1
                       PROPERTIES TIMEOUT 120 LABELS "metamorphic;adversarial")

  add_executable(graphenedb_cli_reason_tests tests/test_cli_reason.cpp)
  target_link_libraries(graphenedb_cli_reason_tests PRIVATE graphenedb)
  if(TARGET graphenedb_cli)
    add_test(NAME graphenedb_cli_reason_tests
             COMMAND graphenedb_cli_reason_tests $<TARGET_FILE:graphenedb_cli>)
  endif()

  add_executable(graphenedb_generic_reasoning_pipeline_tests
                 tests/test_generic_reasoning_pipeline.cpp)
  target_link_libraries(graphenedb_generic_reasoning_pipeline_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_generic_reasoning_pipeline_tests
           COMMAND graphenedb_generic_reasoning_pipeline_tests)

  add_executable(graphenedb_ontology_tests tests/test_ontology_integrity.cpp)
  target_link_libraries(graphenedb_ontology_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_ontology_tests COMMAND graphenedb_ontology_tests)

  add_executable(graphenedb_untrusted_observed_provenance_tests
                 tests/test_untrusted_observed_provenance.cpp)
  target_link_libraries(graphenedb_untrusted_observed_provenance_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_untrusted_observed_provenance_tests
           COMMAND graphenedb_untrusted_observed_provenance_tests)
  set_tests_properties(graphenedb_untrusted_observed_provenance_tests
                       PROPERTIES LABELS "security;provenance;issue-135")

  add_executable(graphenedb_relation_direction_tests
                 tests/test_polymath_relation_direction.cpp)
  target_link_libraries(graphenedb_relation_direction_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_relation_direction_tests
           COMMAND graphenedb_relation_direction_tests)
  set_tests_properties(graphenedb_relation_direction_tests
                       PROPERTIES LABELS "ontology;semantic-safety")

  add_executable(graphenedb_hypokosh_runtime_tests tests/test_hypokosh_runtime.cpp)
  target_link_libraries(graphenedb_hypokosh_runtime_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_hypokosh_runtime_tests
           COMMAND graphenedb_hypokosh_runtime_tests)

  add_executable(graphenedb_opposition_scope_tests tests/test_opposition_scope.cpp)
  target_link_libraries(graphenedb_opposition_scope_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_opposition_scope_tests
           COMMAND graphenedb_opposition_scope_tests)

  add_executable(graphenedb_stability_critic_adversarial_tests
                 tests/test_stability_critic_adversarial.cpp)
  target_link_libraries(graphenedb_stability_critic_adversarial_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_stability_critic_adversarial_tests
           COMMAND graphenedb_stability_critic_adversarial_tests)

  add_executable(graphenedb_lyapunov_critic_tests
                 tests/test_lyapunov_critic.cpp)
  target_link_libraries(graphenedb_lyapunov_critic_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_lyapunov_critic_tests
           COMMAND graphenedb_lyapunov_critic_tests)

  add_executable(graphenedb_active_family_tests tests/test_active_vs_retired_family.cpp)
  target_link_libraries(graphenedb_active_family_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_active_family_tests COMMAND graphenedb_active_family_tests)

  add_executable(graphenedb_fiber_bundle_v2_tests
                 tests/test_fiber_bundle_v2.cpp)
  target_link_libraries(graphenedb_fiber_bundle_v2_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_fiber_bundle_v2_tests
           COMMAND graphenedb_fiber_bundle_v2_tests)

  add_executable(graphenedb_epistemic_lineage_tests
                 tests/test_epistemic_lineage.cpp)
  target_link_libraries(graphenedb_epistemic_lineage_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_epistemic_lineage_tests
           COMMAND graphenedb_epistemic_lineage_tests)

  add_executable(graphenedb_path_verifier_tests
                 tests/test_path_verifier.cpp)
  target_link_libraries(graphenedb_path_verifier_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_path_verifier_tests
           COMMAND graphenedb_path_verifier_tests)

  add_executable(graphenedb_epistemic_control_tests
                 tests/test_epistemic_control.cpp)
  target_link_libraries(graphenedb_epistemic_control_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_epistemic_control_tests
           COMMAND graphenedb_epistemic_control_tests)

  add_executable(graphenedb_epistemic_process_v3_cycle4_tests
                 tests/test_epistemic_process_v3_cycle4.cpp)
  target_link_libraries(graphenedb_epistemic_process_v3_cycle4_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_epistemic_process_v3_cycle4_tests
           COMMAND graphenedb_epistemic_process_v3_cycle4_tests)

  add_executable(graphenedb_epistemic_receipt_tests
                 tests/test_epistemic_receipt.cpp)
  target_link_libraries(graphenedb_epistemic_receipt_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_epistemic_receipt_tests
           COMMAND graphenedb_epistemic_receipt_tests)

  add_executable(graphenedb_pi34_promotion_readiness_tests
                 tests/test_pi34_promotion_readiness.cpp)
  target_link_libraries(graphenedb_pi34_promotion_readiness_tests PRIVATE graphenedb)
  target_precompile_headers(graphenedb_pi34_promotion_readiness_tests PRIVATE <cctype> <cstdlib>)
  add_test(NAME graphenedb_pi34_promotion_readiness_tests
           COMMAND graphenedb_pi34_promotion_readiness_tests)
  set_tests_properties(graphenedb_pi34_promotion_readiness_tests
                       PROPERTIES TIMEOUT 120 LABELS "pi3.4;promotion-readiness")

  if(TARGET graphenedb_server AND NOT WIN32)
    add_test(NAME graphenedb_server_hypokosh_runtime_contract_tests
             COMMAND ${Python3_EXECUTABLE}
                     ${CMAKE_CURRENT_SOURCE_DIR}/scripts/server_hypokosh_runtime_contract_test.py
                     $<TARGET_FILE:graphenedb_server>)
    set_tests_properties(graphenedb_server_hypokosh_runtime_contract_tests
                         PROPERTIES TIMEOUT 120)
  endif()
endif()

if(GRAPHENEDB_BUILD_EXAMPLES AND NOT GRAPHENEDB_BUILD_FUZZERS)
  add_executable(graphenedb_hypokosh_runtime_demo examples/hypokosh_runtime.cpp)
  target_link_libraries(graphenedb_hypokosh_runtime_demo PRIVATE graphenedb)

  add_executable(graphenedb_epistemic_flagship_demo
                 examples/epistemic_flagship_demo.cpp)
  target_link_libraries(graphenedb_epistemic_flagship_demo PRIVATE graphenedb)

  add_executable(graphenedb_epistemic_flagship_perturbations
                 examples/epistemic_flagship_perturbations.cpp)
  target_link_libraries(graphenedb_epistemic_flagship_perturbations PRIVATE graphenedb)
endif()

if(GRAPHENEDB_BUILD_BENCH)
  add_executable(graphenedb_dialectic_intervention_bench
                 bench/bench_dialectic_intervention.cpp)
  target_link_libraries(graphenedb_dialectic_intervention_bench PRIVATE graphenedb)
endif()

if(GRAPHENEDB_BUILD_EXAMPLES)
  add_executable(moolbase_customer_showcase examples/customer_showcase/engine.cpp)
  target_link_libraries(moolbase_customer_showcase PRIVATE graphenedb)
endif()

if(GRAPHENEDB_BUILD_TESTS AND NOT WIN32)
  add_executable(graphenedb_atomic_lifecycle_tests tests/test_atomic_lifecycle.cpp)
  target_link_libraries(graphenedb_atomic_lifecycle_tests PRIVATE graphenedb)
  add_test(NAME graphenedb_atomic_lifecycle_tests COMMAND graphenedb_atomic_lifecycle_tests)
endif()

option(GRAPHENEDB_BUILD_EGPM "Build isolated EGPM research adapter" OFF)
if(GRAPHENEDB_BUILD_EGPM)
  add_executable(egpm_dense_native benchmarks/egpm01/dense_native.cpp)
  target_link_libraries(egpm_dense_native PRIVATE graphenedb)
  add_executable(egpm_graph_native benchmarks/egpm01/graph_native.cpp)
  target_link_libraries(egpm_graph_native PRIVATE graphenedb)
  if(GRAPHENEDB_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    foreach(smoke IN ITEMS graph_smoke staged_smoke candidate_smoke candidate_smoke08)
      add_test(NAME egpm_${smoke} COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/egpm01/${smoke}.py $<TARGET_FILE:egpm_graph_native>)
      set_tests_properties(egpm_${smoke} PROPERTIES LABELS egpm TIMEOUT 90)
    endforeach()
    add_test(NAME egpm_qualification COMMAND ${Python3_EXECUTABLE} -B
      ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/egpm01/test_qualification.py
      $<TARGET_FILE:egpm_graph_native> $<TARGET_FILE:egpm_dense_native>)
    set_tests_properties(egpm_qualification PROPERTIES LABELS egpm TIMEOUT 120)
  endif()
endif()

# The Python wheel ships only this local adapter and the Python package.
if(SKBUILD OR MOOLBASE_BUILD_LOCAL)
  add_executable(moolbase_local tools/moolbase_local.cpp)
  target_link_libraries(moolbase_local PRIVATE graphenedb)
  if(MINGW)
    target_link_options(moolbase_local PRIVATE -static)
  endif()
  install(TARGETS moolbase_local RUNTIME DESTINATION moolbase_installer COMPONENT local_memory)
endif()
