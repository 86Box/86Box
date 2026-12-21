include(../../test_ipo.cmake)
add_executable(net_modem_migration_tests ../net_modem_migration_test.c
    ../../../src/utils/ini.c)
target_include_directories(net_modem_migration_tests PRIVATE
    ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include)
target_compile_features(net_modem_migration_tests PRIVATE c_std_11)
enable_test_ipo(net_modem_migration_tests)
add_test(NAME net_modem_migration COMMAND net_modem_migration_tests
    ${CMAKE_CURRENT_BINARY_DIR}/net-modem-migration-)
