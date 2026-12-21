add_executable(brain main.cpp integration.cpp guidance.cpp)
target_link_libraries(brain PRIVATE brain-runtime)
brain_enable_warnings(brain)
