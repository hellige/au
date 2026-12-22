add_executable(aubenchmark AuBenchmarks.cpp)
target_compile_options(aubenchmark PRIVATE ${AU_CXX_FLAGS})
target_link_libraries(aubenchmark libau benchmark)
au_enable_sanitizers(aubenchmark)
