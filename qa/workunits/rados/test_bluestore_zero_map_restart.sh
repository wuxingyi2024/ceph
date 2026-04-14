#!/usr/bin/env bash

set -euo pipefail
set -x

die() {
    echo "$@"
    exit 1
}

run_expect_succ() {
    echo "RUN_EXPECT_SUCC: $*"
    "$@" || die "expected success, but got failure: $*"
}

wait_for_condition() {
    local what=$1
    local cmd=$2
    local attempts=${3:-60}
    local sleep_s=${4:-1}
    local i

    for ((i = 0; i < attempts; ++i)); do
        if eval "$cmd"; then
            return 0
        fi
        sleep "$sleep_s"
    done
    die "timed out waiting for ${what}"
}

if [ -n "${CEPH_BIN:-}" ]; then
    RADOS_TOOL="${CEPH_BIN}/rados"
    CEPH_TOOL="${CEPH_BIN}/ceph"
    INIT_CEPH="${CEPH_BIN}/init-ceph"
    SMOKE_TOOL="${CEPH_BIN}/ceph_test_rados_zero_map_smoke_pp"
    if [ -z "${CEPH_BUILD_DIR:-}" ]; then
        CEPH_BUILD_DIR=$(cd "${CEPH_BIN}/.." && pwd)
        export CEPH_BUILD_DIR
    fi
else
    RADOS_TOOL=$(command -v rados)
    CEPH_TOOL=$(command -v ceph)
    INIT_CEPH=$(command -v init-ceph)
    SMOKE_TOOL=$(command -v ceph_test_rados_zero_map_smoke_pp)
fi

[ -x "${RADOS_TOOL}" ] || die "couldn't find rados"
[ -x "${CEPH_TOOL}" ] || die "couldn't find ceph"
[ -x "${INIT_CEPH}" ] || die "couldn't find init-ceph"
[ -x "${SMOKE_TOOL}" ] || die "couldn't find ceph_test_rados_zero_map_smoke_pp"

if [ -z "${CEPH_CONF:-}" ]; then
    [ -n "${CEPH_BUILD_DIR:-}" ] || die "CEPH_CONF or CEPH_BUILD_DIR must be set"
    CEPH_CONF="${CEPH_BUILD_DIR}/ceph.conf"
    export CEPH_CONF
fi

POOL=${POOL:-zmap_restart}
OID=${OID:-zero-map-restart}

cleanup() {
    set +e
    "${SMOKE_TOOL}" cleanup "${POOL}" "${OID}" >/dev/null 2>&1 || true
    "${CEPH_TOOL}" osd pool rm "${POOL}" "${POOL}" --yes-i-really-really-mean-it >/dev/null 2>&1 || true
}
trap cleanup EXIT

run_expect_succ "${CEPH_TOOL}" osd pool create "${POOL}" 1 1 replicated
run_expect_succ "${CEPH_TOOL}" osd pool set "${POOL}" size 1 --yes-i-really-mean-it
run_expect_succ "${CEPH_TOOL}" osd pool set "${POOL}" min_size 1
run_expect_succ "${CEPH_TOOL}" osd pool application enable "${POOL}" rados

run_expect_succ "${SMOKE_TOOL}" prepare "${POOL}" "${OID}"

(
    cd "${CEPH_BUILD_DIR:-$(pwd)}"
    run_expect_succ "${INIT_CEPH}" -c "${CEPH_CONF}" stop osd.0
)

wait_for_condition "osd.0 down" \
    "\"${CEPH_TOOL}\" osd dump | grep -q '^osd\\.0 down '"

(
    cd "${CEPH_BUILD_DIR:-$(pwd)}"
    run_expect_succ "${INIT_CEPH}" -c "${CEPH_CONF}" start osd.0
)

wait_for_condition "osd.0 up" \
    "\"${CEPH_TOOL}\" osd dump | grep -q '^osd\\.0 up '"
wait_for_condition "pg active+clean" \
    "\"${CEPH_TOOL}\" pg stat | grep -q 'active+clean'"

run_expect_succ "${SMOKE_TOOL}" verify "${POOL}" "${OID}"

echo "zero_map_restart_smoke=passed"
