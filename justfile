plugin_name := "libhyprland-vdm"
plugin_so   := justfile_directory() / "build" / plugin_name + ".so"

default: build

configure:
    cmake -B build

build: configure
    cmake --build build

install: build
    cmake --install build

uninstall:
    rm -f ~/.config/hypr/plugins/{{plugin_name}}.so

load: build
    hyprctl plugin load {{plugin_so}}

unload:
    hyprctl plugin unload {{plugin_so}}

reload: build
    hyprctl plugin unload {{plugin_so}} || true
    hyprctl plugin load {{plugin_so}}

# Reload the plugin in the running session and show its state
test: reload
    sleep 1
    hyprctl vdstatus
    hyprctl vdwindows

# Unit tests of the pure logic (GoogleTest, through CTest)
unit: build
    ctest --test-dir build --output-on-failure

# Flags: -r user rules, -w windows, -p plugin from config, -k keep instance.
# Never touches the running session.
# End-to-end checks in a nested Hyprland (3 monitors, dbg/hyprland_test.lua)
smoke *ARGS: build
    dbg/smoke_test.sh {{ARGS}}

# Every smoke scenario, one nested instance each; fails if any fails.
smoke-all: build
    #!/usr/bin/env bash
    rc=0
    echo "### unit"
    ctest --test-dir build --output-on-failure || rc=1
    for opts in "" "-r" "-w" "-r -w" "-p"; do
        echo "### smoke $opts"
        dbg/smoke_test.sh $opts || rc=1
    done
    exit $rc

# Unit and smoke tests in a container with a headless parent compositor: nothing on the screen.
# Same flags as smoke. Needs podman and /dev/dri. Output in build/smoke.
smoke-container *flags:
    dbg/runner/run.sh {{flags}}

# The same with another Hyprland built from source: `just smoke-next [branch, tag or commit] [flags]`,
# default main. Output in build/smoke-next. Needs the network; slow the first time for each commit.
smoke-next *args:
    dbg/runner/next/run.sh {{args}}

# Run clang-tidy on all sources (uses a separate build dir to avoid
# polluting the normal build cache with the extra clang-tidy overhead).
tidy:
    cmake -B build-tidy -DENABLE_CLANG_TIDY=ON
    cmake --build build-tidy

clean:
    rm -rf build

rebuild: clean build

# Install the plugin with hyprpm in a container, as a user would (needs the network)
hyprpm-container:
    dbg/runner/hyprpm/run.sh
