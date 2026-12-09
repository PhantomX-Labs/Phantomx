add_executable(phantomx_unit_tests
  unit/test_main.cpp
  unit/test_types.cpp
  unit/test_config.cpp
  unit/test_serialization.cpp
  unit/test_cli.cpp
  unit/test_protocol_vectors.cpp
  unit/test_chainparams.cpp
  unit/test_crypto.cpp
  unit/test_utxo.cpp
  unit/test_database.cpp
  unit/test_poi.cpp
  unit/test_consensus.cpp
  unit/test_pool_only_consensus.cpp
  unit/test_cpu_mining.cpp
  unit/test_checkpoint.cpp
  unit/test_rewards.cpp
  unit/test_property.cpp
  unit/test_pool.cpp
  unit/test_pool_allocation.cpp
  unit/test_d14_regtest.cpp
  unit/test_rpc.cpp
  unit/test_reorg.cpp
)
target_link_libraries(phantomx_unit_tests PRIVATE PhantomX::common)
target_include_directories(phantomx_unit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(phantomx_unit_tests PRIVATE
  PHANTOMX_TEST_POI_DEV_CONF="${CMAKE_CURRENT_SOURCE_DIR}/config/poi-dev.conf"
  PHANTOMX_TEST_POI_PROD_CONF="${CMAKE_CURRENT_SOURCE_DIR}/config/poi-prod.conf"
  PHANTOMX_TEST_POI_SESSION_CONF="${CMAKE_CURRENT_SOURCE_DIR}/config/poi-session.conf"
  PHANTOMX_TEST_POI_D14_CONF="${CMAKE_CURRENT_SOURCE_DIR}/config/poi-d14.conf"
  PHANTOMX_TEST_POI_D14_REWARD_CONF="${CMAKE_CURRENT_SOURCE_DIR}/config/poi-d14-reward.conf")
target_compile_features(phantomx_unit_tests PRIVATE cxx_std_20)
phantomx_apply_warnings(phantomx_unit_tests)
add_test(NAME phantomx.unit COMMAND phantomx_unit_tests)
find_program(PHX_NODE_EXECUTABLE node)
find_program(PHX_PYTHON_EXECUTABLE python3)
find_program(PHX_OPENSSL_EXECUTABLE openssl)
if(PHX_NODE_EXECUTABLE AND PHX_PYTHON_EXECUTABLE)
  add_test(NAME phantomx.pool_only.signer_double_sign
    COMMAND bash ${CMAKE_SOURCE_DIR}/tests/test_verifier_signer_double_sign.sh)
  add_test(NAME phantomx.anti_sybil.audit_backup
    COMMAND bash ${CMAKE_SOURCE_DIR}/tests/test_audit_backup.sh)
  add_test(NAME phantomx.anti_sybil.vps_profile
    COMMAND bash ${CMAKE_SOURCE_DIR}/tests/test_vps_profile.sh)
endif()
if(PHX_OPENSSL_EXECUTABLE)
  add_test(NAME phantomx.anti_sybil.security_ca
    COMMAND bash ${CMAKE_SOURCE_DIR}/tests/test_security_ca.sh)
endif()

if(PHANTOMX_BUILD_INTEGRATION_TESTS)
  add_executable(phantomx_integration_tests
    integration/test_integration.cpp
  )
  target_link_libraries(phantomx_integration_tests PRIVATE PhantomX::common)
  target_include_directories(phantomx_integration_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(phantomx_integration_tests PRIVATE
    PHANTOMX_TEST_POI_DEV_CONF="${CMAKE_CURRENT_SOURCE_DIR}/config/poi-dev.conf")
  target_compile_features(phantomx_integration_tests PRIVATE cxx_std_20)
  phantomx_apply_warnings(phantomx_integration_tests)
  add_test(NAME phantomx.integration COMMAND phantomx_integration_tests)

  add_executable(phantomx_wallet_integration_tests
    integration/test_wallet_integration.cpp
  )
  target_link_libraries(phantomx_wallet_integration_tests PRIVATE PhantomX::common)
  target_include_directories(phantomx_wallet_integration_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_features(phantomx_wallet_integration_tests PRIVATE cxx_std_20)
  phantomx_apply_warnings(phantomx_wallet_integration_tests)
  add_test(NAME phantomx.integration.wallet COMMAND phantomx_wallet_integration_tests)

  add_executable(phantomx_network_tests
    network/test_p2p.cpp
  )
  target_link_libraries(phantomx_network_tests PRIVATE PhantomX::common)
  target_include_directories(phantomx_network_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_features(phantomx_network_tests PRIVATE cxx_std_20)
  phantomx_apply_warnings(phantomx_network_tests)
  add_test(NAME phantomx.network COMMAND phantomx_network_tests)

  add_executable(phantomx_anti_sybil_tests
    poi/anti_sybil/test_anti_sybil.cpp
  )
  target_link_libraries(phantomx_anti_sybil_tests PRIVATE PhantomX::common)
  target_include_directories(phantomx_anti_sybil_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_features(phantomx_anti_sybil_tests PRIVATE cxx_std_20)
  phantomx_apply_warnings(phantomx_anti_sybil_tests)
  add_test(NAME phantomx.poi.anti_sybil COMMAND phantomx_anti_sybil_tests)

  add_executable(phantomx_verifier_tests
    verifier/test_verifier.cpp
  )
  target_link_libraries(phantomx_verifier_tests PRIVATE PhantomX::common)
  target_include_directories(phantomx_verifier_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_features(phantomx_verifier_tests PRIVATE cxx_std_20)
  phantomx_apply_warnings(phantomx_verifier_tests)
  add_test(NAME phantomx.verifier COMMAND phantomx_verifier_tests)

  # Smoke tests for executables
  add_test(NAME phantomx.smoke.phantomxd COMMAND phantomxd --version)
  add_test(NAME phantomx.smoke.cli COMMAND phantomx-cli --version)
  add_test(NAME phantomx.smoke.wallet COMMAND phantomx-wallet --version)
endif()
