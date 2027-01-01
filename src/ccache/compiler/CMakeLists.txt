set(
  sources
  argumentfile.cpp
  check.cpp
  clang.cpp
  msvc.cpp
)

file(GLOB headers *.hpp)
list(APPEND sources ${headers})

target_sources(ccache_framework PRIVATE ${sources})
