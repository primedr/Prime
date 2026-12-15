# CMakeLists.txt  (root level)

cmake_minimum_required(VERSION 3.14...3.24)

project(Prime
    VERSION 0.1
    DESCRIPTION "Lightweight C++17 framework for concurrent, event-driven applications"
    LANGUAGES CXX
)

# Optional: global C++ standard (you can also set it per target)
set(CMAKE_CXX_STANDARD          17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS        OFF)

# Nice feature: show folder structure in IDEs (Xcode, VS, CLion, etc.)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# Enable CTest from the build root so `ctest` runs every project's tests and examples
enable_testing()

# ─────────────────────────────────────────────────────────────
# Add the subdirectories that contain their own CMakeLists.txt
# ─────────────────────────────────────────────────────────────

add_subdirectory(core)
#add_subdirectory(executor)
add_subdirectory(notification)

# ─────────────────────────────────────────────────────────────
# (Optional) Create the main executable and link everything
# ─────────────────────────────────────────────────────────────
# Uncomment/adapt this part according to your needs

# add_executable(${PROJECT_NAME}
#     main.cpp
# )

# target_link_libraries(${PROJECT_NAME} PRIVATE
#     CoreLib          # ← target name you defined in core/CMakeLists.txt
#     ModuleLib
#     NotificationLib
# )

# Optional: install rules, packaging, tests, etc. can go here