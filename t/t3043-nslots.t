#!/bin/sh

test_description='Test nslots calculation with multiple RV1 writers'

. "$(dirname "$0")/sharness.sh"

export FLUX_SCHED_MODULE=none
if test -z "$FLUX_SCHED_TEST_INSTALLED"; then
    export LD_LIBRARY_PATH="${SHARNESS_BUILD_DIRECTORY}/resource/modules:${SHARNESS_BUILD_DIRECTORY}/qmanager/modules${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
test_under_flux 2

cmd_dir="${SHARNESS_TEST_SRCDIR}/data/resource/commands/nslots"
exp_dir="${SHARNESS_TEST_SRCDIR}/data/resource/expected/nslots"
jgf="${SHARNESS_TEST_SRCDIR}/data/resource/jgfs/tiny.json"
rv1exec_graph="${SHARNESS_TEST_SRCDIR}/data/resource/rv1exec/tiny_rv1exec.json"
query="../../resource/utilities/resource-query"

run_nslots_test () {
    test_number=$1
    description=$2
    writer=$3
    expected_number=$4
    policy=$5
    traverser=$6

    cmd_file="${cmd_dir}/cmds$(printf "%02d" "${test_number}").in"
    generated_cmds="cmds$(printf "%03d" "${test_number}")"
    output_file="$(printf "%03d" "${expected_number}").R.out"
    expected_file="${exp_dir}/$(printf "%03d" "${expected_number}").R.out"

    test_expect_success "${writer}: ${description}" "
        sed 's~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g' ${cmd_file} > ${generated_cmds} &&
        ${query} -L ${jgf} -f jgf -F ${writer} -S CA -P ${policy} ${traverser:+-T "${traverser}"} -t ${output_file} < ${generated_cmds} &&
        test_cmp ${output_file} ${expected_file}
    "
}

run_writer_tests () {
    writer=$1
    expected_offset=$2

    run_nslots_test 1 \
        "nslots of a full hierarchical jobspec" \
        "${writer}" "$((expected_offset + 1))" high ""

    run_nslots_test 2 \
        "slot count multiplied by higher-order resources" \
        "${writer}" "$((expected_offset + 2))" high ""

    run_nslots_test 3 \
        "nslots for slot ranges" \
        "${writer}" "$((expected_offset + 3))" high ""

    run_nslots_test 4 \
        "slot type as the top resource" \
        "${writer}" "$((expected_offset + 4))" high ""

    run_nslots_test 5 \
        "multiple moldable requests" \
        "${writer}" "$((expected_offset + 5))" high ""

    run_nslots_test 6 \
        "complex allocation sequence" \
        "${writer}" "$((expected_offset + 6))" first ""

    run_nslots_test 7 \
        "nslots calculation with or_slots" \
        "${writer}" "$((expected_offset + 7))" high flexible

    run_nslots_test 8 \
        "nslots calculation with xor_slots" \
        "${writer}" "$((expected_offset + 8))" high flexible
}

run_writer_tests rv1 0
run_writer_tests rv1_nosched 8
run_writer_tests rv1_shorthand 16

run_nslots_test 9 \
    'satisfiability probe does not alter the next allocation nslots' \
    rv1_nosched 25 first ""

run_nslots_test 10 \
    'node-exclusive satisfiability probe does not alter nslots' \
    rv1_nosched 26 hinodex ""

run_nslots_test 11 \
    'failed node-slot match does not alter low-policy nslots' \
    rv1_nosched 27 low ""

run_nslots_test 12 \
    'failed node-slot match does not alter high-policy nslots' \
    rv1_nosched 28 high ""

run_nslots_test 13 \
    'nslots emission remains enabled after an R update' \
    rv1_nosched 29 first ""

test_expect_success 'update allocate rv1exec: reject invalid counts without allocating either rank' '
    for n in -1 0 1 null 2147483648 \"8\"; do
        jq ".execution.nslots = $n" "$rv1exec_graph" > bad.R &&
        cat >cmds_bad <<-EOF &&
	update allocate rv1exec bad.R 1 0 3600
	update allocate rv1exec $rv1exec_graph 2 0 3600
	quit
EOF
        ${query} -L "$rv1exec_graph" -f rv1exec -F rv1_nosched -P high -t bad.out <cmds_bad &&
        grep -q "No matching resources found" bad.out &&
        grep -B1 "RESOURCES=ALLOCATED" bad.out | grep -q "JOBID=2" || return 1
    done
'

# Compare the returned R with the original allocation, even on a retry.
check_update () {
    flux ion-resource update "$1" "$2" > update.out &&
    awk 'NR==5' update.out | jq -eS . > update.json &&
    jq -S . "${3:-$1}" > expected.json &&
    test_cmp expected.json update.json
}

test_expect_success 'update: generate an RV1 allocation with one slot per rank' '
    load_resource match-format=rv1 policy=high &&
    flux run --dry-run -N2 -n2 -t1h hostname > basic.json &&
    flux ion-resource match without_allocating basic.json > match.out &&
    awk "NR==5" match.out > original.R &&
    jq -e ".execution.nslots == 2" original.R
'

test_expect_success 'update: reject invalid counts before recording the job' '
    for n in 0 -1 1 null 2147483648 \"2\"; do
        jq ".execution.nslots = $n" original.R > bad.R &&
        test_must_fail flux ion-resource update bad.R 1 || return 1
    done
'

test_expect_success 'update: existing job keeps its original count on retry' '
    check_update original.R 1 &&
    test_when_finished "flux ion-resource cancel 1" &&
    jq ".execution.nslots = 3" original.R > changed.R &&
    check_update changed.R 1 original.R &&
    jq "del(.execution.nslots)" original.R > missing.R &&
    check_update missing.R 1 original.R &&
    jq ".execution.nslots = 0" original.R > zero.R &&
    check_update zero.R 1 original.R
'

test_expect_success 'update: new job preserves a count above the rank count' '
    jq ".execution.nslots = 3" original.R > larger.R &&
    check_update larger.R 2 &&
    test_when_finished "flux ion-resource cancel 2" &&
    check_update original.R 2 larger.R
'

test_expect_success 'update: legacy job stays without a count on retry' '
    jq "del(.execution.nslots)" original.R > legacy.R &&
    check_update legacy.R 3 &&
    test_when_finished "flux ion-resource cancel 3" &&
    check_update legacy.R 3 &&
    check_update original.R 3 legacy.R
'

test_expect_success 'nslots emission survives resource module reload' '
    remove_resource &&
    load_resource  &&
    load_qmanager_sync &&
    flux submit -n2 true > before.id &&
    flux job wait-event -qt 30 $(cat before.id) clean &&
    flux job info $(cat before.id) R | jq -e ".execution.nslots == 2" &&
    flux submit -n1 sleep 60 > running.id &&
    flux job wait-event -qt 30 $(cat running.id) start &&
    remove_qmanager &&
    remove_resource &&
    load_resource &&
    load_qmanager_sync &&
    flux submit -n2 true > after.id &&
    flux job wait-event -qt 30 $(cat after.id) clean &&
    flux job info $(cat after.id) R | jq -e ".execution.nslots == 2" &&
    flux cancel $(cat running.id) &&
    flux job wait-event $(cat running.id) clean
'
remove_qmanager
remove_resource

test_done