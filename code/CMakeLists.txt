cmake_minimum_required(VERSION 3.18)

project(EDA093-lab1 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(lsh
    lsh.c
    parse.c
)

# Prefer unquoted compile options (cleaner; functionally equivalent)
target_compile_options(lsh PRIVATE -ggdb3 -O0 -Wall -Wextra -Wpedantic)

# Try to find Readline properly (optional but nicer)
find_package(Readline)
if (Readline_FOUND)
    target_link_libraries(lsh PRIVATE Readline::Readline)
else()
    # Fallback: manual linking (adjust if termcap not present)
    target_link_libraries(lsh PRIVATE readline termcap)
endif()

# Helps tools (clangd, VS Code IntelliSense)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)