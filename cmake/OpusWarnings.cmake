# SPDX-License-Identifier: GPL-3.0-or-later
# opus_warnings: the warning and conformance flags every first-party target links privately.
# Third-party headers included with <...> are treated as external and do not trigger /WX.

add_library(opus_warnings INTERFACE)

if(MSVC)
    # C4702 (unreachable code) is raised by the optimizer inside inlined Qt templates, which
    # /external cannot silence; it fires on qmlcachegen output. It has no value for our own code.
    # C4864 (missing `template` before a dependent template name) is raised by MSVC 19.52
    # (VS 2026, on the CI runner; VS 2022 does not) on qmlcachegen output for TrackRow.qml. The generated
    # sources sit in our own targets, so it can only be turned off for the whole target; clang
    # and GCC builds still report the same mistake as an error in our own code.
    target_compile_options(opus_warnings INTERFACE
        /W4 /WX /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /EHsc
        /external:anglebrackets /external:W0 /wd4702 /wd4864)
    target_compile_definitions(opus_warnings INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
else()
    target_compile_options(opus_warnings INTERFACE -Wall -Wextra -Wpedantic -Werror)
endif()

if(OPUS_ENABLE_ASAN)
    if(MSVC)
        target_compile_options(opus_warnings INTERFACE /fsanitize=address)
    else()
        target_compile_options(opus_warnings INTERFACE -fsanitize=address -fno-omit-frame-pointer)
        target_link_options(opus_warnings INTERFACE -fsanitize=address)
    endif()
endif()
