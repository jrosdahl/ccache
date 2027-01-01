SUITE_compiler_identification_PROBE() {
    if $HOST_OS_WINDOWS || $HOST_OS_CYGWIN; then
        echo "compiler wrappers require executable shell scripts"
    elif ! $COMPILER_TYPE_GCC && ! $COMPILER_TYPE_CLANG; then
        echo "requires GCC or Clang"
    fi
}

SUITE_compiler_identification_SETUP() {
    export CCACHE_TEMPDIR="$CCACHE_DIR/tmp"
    export CCACHE_DISABLE_CACHE_MIN_AGE=1

    generate_code 1 test.c

    cat >driver <<EOF
#!/bin/sh
if [ "\$PROBE_BEHAVIOR" = unicode ] && [ -n "\${VS_UNICODE_OUTPUT+x}" ]; then
    exit 1
fi
case "\$1:\$2" in
    -E:*/compiler-probe.tmp.*.c)
        [ "\$CCACHE_DISABLE" = 1 ] || exit 1
        echo probe >>probes
        case "\$PROBE_BEHAVIOR" in
            unknown)   exec $COMPILER -undef "\$@" ;;
            malformed) echo "unrelated output"; exit 0 ;;
            intel)     exec $COMPILER -D__INTEL_LLVM_COMPILER=\$INTEL_VERSION "\$@" ;;
            classic)   exec $COMPILER \$INTEL_MACROS "\$@" ;;
            version)   echo "ccache_compiler_probe \$PROBE_FAMILY \$PROBE_VERSION"; exit 0 ;;
            mpi)       echo "ccache_compiler_probe \${I_MPI_CC:-\$I_MPI_CXX} 12 0 0"; exit 0 ;;
            prefix)    [ "\$PROBE_SETUP" = 1 ] || exit 1 ;;
            fail)      exit 1 ;;
            slow)      sleep 0.2 ;;
            blocked)   touch probe-started
                       for i in \$(seq 100); do
                           [ -f release-probe ] && break
                           sleep 0.1
                       done
                       ;;
        esac
        ;;
esac
exec $COMPILER "\$@"
EOF
    chmod +x driver
}

SUITE_compiler_identification() {
    local check
    local family=gcc
    if $COMPILER_TYPE_CLANG; then
        family=clang
    fi

    local detected_family=$family
    if $COMPILER_TYPE_CLANG && $COMPILER_USES_MSVC; then
        detected_family=other
    fi

    for check in mtime content; do
        # ---------------------------------------------------------------------
        TEST "Reuse and invalidate compiler identification with $check"

        CCACHE_DEBUG=1 CCACHE_COMPILERCHECK=$check $CCACHE ./driver -c test.c
        expect_contains test.o.*.ccache-log "Compiler type: $detected_family"
        expect_contains test.o.*.ccache-log "Reported compiler version:"
        expect_stat cache_miss 1

        CCACHE_COMPILERCHECK=$check $CCACHE ./driver -c test.c
        expect_stat preprocessed_cache_hit 1
        expect_equal "$(wc -l <probes | tr -d ' ')" 1

        cp driver replacement
        echo "# Updated wrapper" >>replacement
        mv replacement driver
        CCACHE_COMPILERCHECK=$check $CCACHE ./driver -c test.c
        expect_equal "$(wc -l <probes | tr -d ' ')" 2
    done

    local variable
    for variable in I_MPI_CC I_MPI_CXX; do
        # ---------------------------------------------------------------------
        TEST "Changing $variable invalidates compiler identification"

        I_MPI_CC= I_MPI_CXX= PROBE_BEHAVIOR=mpi env "$variable=gcc" CCACHE_DEBUG=1 $CCACHE ./driver -E test.c -o test.i
        expect_contains test.i.*.ccache-log "Compiler type: gcc"

        rm test.i.*.ccache-log
        I_MPI_CC= I_MPI_CXX= PROBE_BEHAVIOR=mpi env "$variable=clang" CCACHE_DEBUG=1 $CCACHE ./driver -E test.c -o test.i
        expect_contains test.i.*.ccache-log "Compiler type: clang"
        expect_equal "$(wc -l <probes | tr -d ' ')" 2
    done

    # -------------------------------------------------------------------------
    TEST "Compiler probing uses prefix_command_cpp"

    cat >prefix <<'EOF'
#!/bin/sh
export PROBE_SETUP=1
exec "$@"
EOF
    chmod +x prefix

    PROBE_SETUP=0 PROBE_BEHAVIOR=prefix $CCACHE ./driver -c test.c
    expect_stat compiler_identification_failed 1
    expect_stat cache_miss 0

    export CCACHE_PREFIX_CPP="$PWD/prefix"
    PROBE_BEHAVIOR=prefix $CCACHE ./driver -c test.c
    expect_stat cache_miss 1
    PROBE_BEHAVIOR=prefix $CCACHE ./driver -c test.c
    expect_stat preprocessed_cache_hit 1
    expect_equal "$(wc -l <probes | tr -d ' ')" 2

    # -------------------------------------------------------------------------
    TEST "Different cache directories can share compiler probe results"

    $CCACHE ./driver -c test.c
    CCACHE_DIR="$PWD/other-cache" CCACHE_CONFIGPATH="$PWD/other-cache/ccache.conf" $CCACHE ./driver -c test.c
    expect_equal "$(wc -l <probes | tr -d ' ')" 1

    # -------------------------------------------------------------------------
    TEST "VS_UNICODE_OUTPUT is unset for the compiler"

    VS_UNICODE_OUTPUT=test PROBE_BEHAVIOR=unicode $CCACHE ./driver -c test.c
    expect_stat cache_miss 1
    expect_exists test.o

    # -------------------------------------------------------------------------
    TEST "The default check invalidates the probe and result after touching the compiler"

    $CCACHE ./driver -c test.c
    # Change the metadata even on filesystems with coarse timestamps.
    backdate driver

    $CCACHE ./driver -c test.c
    expect_equal "$(wc -l <probes | tr -d ' ')" 2
    expect_stat cache_miss 2

    # -------------------------------------------------------------------------
    TEST "The content check reuses the probe and result after touching the compiler"

    export CCACHE_DEBUG=1

    CCACHE_COMPILERCHECK=content $CCACHE ./driver -c test.c
    local digest_locks=("$CCACHE_TEMPDIR"/compiler-digest-*.lock)
    expect_equal "${#digest_locks[@]}" 1
    expect_exists "${digest_locks[0]%.lock}"
    expect_equal "$(grep -c 'Hashing compiler content:' test.o.*.ccache-log)" 1

    rm test.o.*.ccache-log
    CCACHE_COMPILERCHECK=content $CCACHE ./driver -c test.c
    expect_not_contains test.o.*.ccache-log "Hashing compiler content:"

    rm test.o.*.ccache-log
    backdate driver
    CCACHE_COMPILERCHECK=content $CCACHE ./driver -c test.c
    expect_equal "$(grep -c 'Hashing compiler content:' test.o.*.ccache-log)" 1
    expect_equal "$(wc -l <probes | tr -d ' ')" 1
    expect_stat preprocessed_cache_hit 2

    rm test.o.*.ccache-log
    echo "# Updated wrapper" >>driver
    CCACHE_COMPILERCHECK=content $CCACHE ./driver -c test.c
    expect_equal "$(grep -c 'Hashing compiler content:' test.o.*.ccache-log)" 1
    expect_equal "$(wc -l <probes | tr -d ' ')" 2
    expect_stat cache_miss 2

    local read_only
    for read_only in CCACHE_READONLY CCACHE_READONLY_DIRECT; do
        # ---------------------------------------------------------------------
        TEST "Reuse compiler metadata with $read_only"

        unset CCACHE_NODIRECT
        export CCACHE_DEBUG=1
        export CCACHE_COMPILERCHECK=content
        export "$read_only=1"

        $CCACHE ./driver -c test.c
        expect_equal "$(grep -c 'Hashing compiler content:' test.o.*.ccache-log)" 1
        rm test.o.*.ccache-log

        $CCACHE ./driver -c test.c
        expect_not_contains test.o.*.ccache-log "Hashing compiler content:"
        expect_equal "$(wc -l <probes | tr -d ' ')" 1
        expect_stat cache_miss 2
        expect_stat files_in_cache 0
    done

    # -------------------------------------------------------------------------
    TEST "Concurrent invocations share a compiler probe"

    local -a pids=()
    local i pid
    for i in {1..8}; do
        CCACHE_TEMPDIR="$PWD/tmp" PROBE_BEHAVIOR=slow $CCACHE ./driver -c test.c -o "test$i.o" &
        pids+=("$!")
    done
    for pid in "${pids[@]}"; do
        wait "$pid" || test_failed "Concurrent compilation failed"
    done
    expect_equal "$(wc -l <probes | tr -d ' ')" 1

    local locks=(tmp/compiler-probe-*.lock)
    expect_equal "${#locks[@]}" 1
    expect_exists "${locks[0]}"
    expect_exists "${locks[0]%.lock}"

    # -------------------------------------------------------------------------
    TEST "A probe runs independently if the lock times out"

    PROBE_BEHAVIOR=blocked $CCACHE ./driver -c test.c -o first.o &
    pid=$!
    for i in {1..100}; do
        [ -f probe-started ] && break
        sleep 0.1
    done
    expect_exists probe-started

    $CCACHE ./driver -c test.c -o second.o
    touch release-probe
    wait "$pid" || test_failed "First compilation failed"
    expect_exists first.o
    expect_exists second.o
    expect_equal "$(wc -l <probes | tr -d ' ')" 2
    expect_stat compiler_identification_failed 0

    # -------------------------------------------------------------------------
    TEST "Explicit compiler type takes precedence and contributes to the key"

    export PROBE_FAMILY=$family
    PROBE_BEHAVIOR=version PROBE_VERSION="12 0 0" $CCACHE ./driver -c test.c
    expect_stat cache_miss 1

    CCACHE_DEBUG=1 PROBE_BEHAVIOR=version PROBE_VERSION="12 0 0" CCACHE_COMPILERTYPE=other $CCACHE ./driver -c test.c
    expect_contains test.o.*.ccache-log "Compiler type: other"
    expect_contains test.o.*.ccache-log "Reported compiler version: 12.0.0"
    expect_equal "$(wc -l <probes | tr -d ' ')" 1
    expect_stat cache_miss 2

    CCACHE_COMPILERTYPE=other $CCACHE ./driver -c test.c
    expect_stat preprocessed_cache_hit 1

    $CCACHE ./driver -c test.c
    expect_stat preprocessed_cache_hit 2

    # -------------------------------------------------------------------------
    TEST "Reported version changes the compilation key with an identical compiler check identity"

    export CCACHE_COMPILERCHECK=none
    export PROBE_FAMILY=$family
    PROBE_BEHAVIOR=version PROBE_VERSION="0 0 0" $CCACHE ./driver -c test.c

    backdate driver
    PROBE_BEHAVIOR=version PROBE_VERSION="0 0 1" $CCACHE ./driver -c test.c
    expect_stat cache_miss 2

    PROBE_BEHAVIOR=version PROBE_VERSION="0 0 1" $CCACHE ./driver -c test.c
    expect_stat preprocessed_cache_hit 1

    # -------------------------------------------------------------------------
    TEST "A probe failure bypasses caching with an explicit compiler type"

    CCACHE_COMPILERTYPE=$family PROBE_BEHAVIOR=fail $CCACHE ./driver -c test.c
    expect_exists test.o
    expect_stat compiler_identification_failed 1
    expect_stat cache_miss 0

    # -------------------------------------------------------------------------
    TEST "Recognized names are probed for their version"

    cp driver "driver-$family"
    CCACHE_DEBUG=1 $CCACHE "./driver-$family" -c test.c
    expect_contains test.o.*.ccache-log "Reported compiler version:"
    expect_equal "$(wc -l <probes | tr -d ' ')" 1

    # -------------------------------------------------------------------------
    TEST "The probe takes precedence over an incorrect filename guess"

    cp driver nvcc
    cp driver icx
    CCACHE_DEBUG=1 $CCACHE ./nvcc -c test.c
    expect_contains test.o.*.ccache-log "Compiler type: $detected_family"

    rm test.o.*.ccache-log
    CCACHE_DEBUG=1 $CCACHE ./icx -c test.c
    expect_contains test.o.*.ccache-log "Compiler type: $detected_family"
    expect_stat cache_miss 2

    # -------------------------------------------------------------------------
    TEST "Compiler check commands run once and invalidate probe records"

    cat >compiler-check <<'EOF'
#!/bin/sh
echo check >>checks
cat revision
EOF
    chmod +x compiler-check
    echo first >revision
    CCACHE_COMPILERCHECK=./compiler-check $CCACHE ./driver -c test.c
    CCACHE_COMPILERCHECK=./compiler-check $CCACHE ./driver -c test.c
    expect_equal "$(wc -l < checks | tr -d ' ')" 2
    expect_equal "$(wc -l <probes | tr -d ' ')" 1
    expect_stat preprocessed_cache_hit 1

    echo second >revision
    CCACHE_COMPILERCHECK=./compiler-check $CCACHE ./driver -c test.c
    expect_equal "$(wc -l < checks | tr -d ' ')" 3
    expect_equal "$(wc -l <probes | tr -d ' ')" 2
    expect_stat cache_miss 2

    # -------------------------------------------------------------------------
    TEST "Compiler check string identifies a probe record"

    CCACHE_COMPILERCHECK=string:first $CCACHE ./driver -c test.c
    CCACHE_COMPILERCHECK=string:first $CCACHE ./driver -c test.c
    expect_equal "$(wc -l <probes | tr -d ' ')" 1

    CCACHE_COMPILERCHECK=string:second $CCACHE ./driver -c test.c
    expect_equal "$(wc -l <probes | tr -d ' ')" 2

    # -------------------------------------------------------------------------
    TEST "Compiler check none uses compiler metadata only for the probe"

    export CCACHE_COMPILERCHECK=none
    $CCACHE ./driver -c test.c
    $CCACHE ./driver -c test.c
    expect_equal "$(wc -l <probes | tr -d ' ')" 1
    expect_stat preprocessed_cache_hit 1

    backdate driver
    $CCACHE ./driver -c test.c
    expect_equal "$(wc -l <probes | tr -d ' ')" 2
    expect_stat preprocessed_cache_hit 2

    # -------------------------------------------------------------------------
    TEST "A probe failure is shared briefly"

    PROBE_BEHAVIOR=fail $CCACHE ./driver -c test.c
    PROBE_BEHAVIOR=fail $CCACHE ./driver -c test.c
    expect_equal "$(wc -l <probes | tr -d ' ')" 1
    expect_exists test.o
    expect_stat compiler_identification_failed 2
    expect_stat cache_miss 0

    # -------------------------------------------------------------------------
    TEST "Missing probe record runs the compiler directly"

    PROBE_BEHAVIOR=malformed $CCACHE ./driver -c test.c
    expect_exists test.o
    expect_stat compiler_identification_failed 1
    expect_stat cache_miss 0

    # -------------------------------------------------------------------------
    TEST "An unrecognized probe falls back to other"

    CCACHE_DEBUG=1 PROBE_BEHAVIOR=unknown $CCACHE ./driver -c test.c
    expect_equal "$(wc -l <probes | tr -d ' ')" 1
    expect_contains test.o.*.ccache-log "Compiler type: other"
    expect_stat cache_miss 1

    PROBE_BEHAVIOR=unknown $CCACHE ./driver -c test.c
    expect_stat preprocessed_cache_hit 1
    expect_stat compiler_identification_failed 0

    # -------------------------------------------------------------------------
    TEST "An ambiguous Clang probe retains version information"

    export PROBE_FAMILY=clang-msvc
    export PROBE_VERSION="18 1 0"
    PROBE_BEHAVIOR=version CCACHE_DEBUG=1 $CCACHE ./driver -E test.c -o test.i
    expect_contains test.i.*.ccache-log "Compiler type: other"
    expect_contains test.i.*.ccache-log "Reported compiler version: 18.1.0"

    rm test.i.*.ccache-log
    PROBE_BEHAVIOR=version CCACHE_COMPILERTYPE=other CCACHE_DEBUG=1 $CCACHE ./driver -E test.c -o test.i
    expect_contains test.i.*.ccache-log "Compiler type: other"
    expect_contains test.i.*.ccache-log "Reported compiler version: 18.1.0"

    local version
    for version in 202110 20250203; do
        # ---------------------------------------------------------------------
        TEST "Intel LLVM version $version"

        CCACHE_DEBUG=1 PROBE_BEHAVIOR=intel INTEL_VERSION=$version $CCACHE ./driver -E test.c -o test.i
        expect_contains test.i.*.ccache-log "Compiler type: icx"
        if [ "$version" = 202110 ]; then
            expect_contains test.i.*.ccache-log "Reported compiler version: 2021.1.0"
        else
            expect_contains test.i.*.ccache-log "Reported compiler version: 2025.2.3"
        fi
    done

    # -------------------------------------------------------------------------
    TEST "Classic Intel compiler version before 2021"

    cp driver icl
    CCACHE_DEBUG=1 PROBE_BEHAVIOR=classic INTEL_MACROS="-D_MSC_VER=1900 -D__INTEL_COMPILER=1910 -D__INTEL_COMPILER_UPDATE=3" \
        $CCACHE ./icl -E test.c -o test.i
    expect_contains test.i.*.ccache-log "Compiler type: icl"
    expect_contains test.i.*.ccache-log "Reported compiler version: 19.1.3"

    # -------------------------------------------------------------------------
    TEST "Classic Intel compiler version from 2021"

    CCACHE_DEBUG=1 PROBE_BEHAVIOR=classic INTEL_MACROS="-D_MSC_VER=1900 -D__INTEL_COMPILER=2021 -D__INTEL_COMPILER_UPDATE=10" \
        $CCACHE ./driver -E test.c -o test.i
    expect_contains test.i.*.ccache-log "Compiler type: icl"
    expect_contains test.i.*.ccache-log "Reported compiler version: 2021.10.0"

    # -------------------------------------------------------------------------
    TEST "Classic Intel compiler without an update macro"

    CCACHE_DEBUG=1 PROBE_BEHAVIOR=classic INTEL_MACROS="-D_MSC_VER=1900 -D__INTEL_COMPILER=1912" \
        $CCACHE ./driver -E test.c -o test.i
    expect_contains test.i.*.ccache-log "Compiler type: icl"
    expect_contains test.i.*.ccache-log "Reported compiler version: 19.1.2"

    # -------------------------------------------------------------------------
    TEST "Classic Intel compiler in Unix mode"

    CCACHE_DEBUG=1 PROBE_BEHAVIOR=classic INTEL_MACROS="-U_MSC_VER -D__INTEL_COMPILER=2021 -D__INTEL_COMPILER_UPDATE=10" \
        $CCACHE ./driver -E test.c -o test.i
    expect_contains test.i.*.ccache-log "Compiler type: other"
    expect_contains test.i.*.ccache-log "Reported compiler version: 2021.10.0"

    # -------------------------------------------------------------------------
    TEST "A QNX target alone does not identify qcc"

    cat >cross-compiler <<EOF
#!/bin/sh
exec $COMPILER -D__QNXNTO__ "\$@"
EOF
    chmod +x cross-compiler
    CCACHE_DEBUG=1 $CCACHE ./cross-compiler -c test.c
    expect_contains test.o.*.ccache-log "Compiler type: other"
    expect_stat cache_miss 1

    CCACHE_DEBUG=1 CCACHE_COMPILERTYPE=qcc $CCACHE ./cross-compiler -E test.c -o test.i
    expect_contains test.i.*.ccache-log "Compiler type: qcc"
    expect_contains test.i.*.ccache-log "Reported compiler version:"

    # -------------------------------------------------------------------------
    TEST "qcc probes the backend selected with -V in a response file"

    cat >qcc <<EOF
#!/bin/sh
if [ "\$1" = -E ] && [ "\$2" = -V12.0,gcc ]; then
    shift 2
    exec $COMPILER -E -D__QNXNTO__ "\$@"
fi
if [ "\$1" = -V12.0,gcc ]; then shift; fi
exec $COMPILER "\$@"
EOF
    chmod +x qcc
    echo -V12.0,gcc >backend.rsp
    CCACHE_DEBUG=1 $CCACHE ./qcc @backend.rsp -c test.c
    expect_contains test.o.*.ccache-log "Compiler type: qcc"
    expect_contains test.o.*.ccache-log "Reported compiler version:"
    expect_stat compiler_identification_failed 0
}
