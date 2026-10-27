#!/bin/sh

test_description='Test numeric comparison constraints in resource matching'

. $(dirname $0)/sharness.sh

query="../../resource/utilities/resource-query"
jgf="${SHARNESS_TEST_SRCDIR}/data/resource/jgfs/cpu_freq_compare.json"

# node0: cpu_freq=3600 MHz; node1: cpu_freq=2400 MHz, ssd
req_ge3000="cpu_freq:'>=3000'"
req_lt3000="cpu_freq:'<3000'"
req_lt1000="cpu_freq:'<1000'"
req_range="cpu_freq:'>=2000' cpu_freq:'<3000'"
req_lt3000_ssd="cpu_freq:'<3000' ssd"
req_ge3000_ssd="cpu_freq:'>=3000' ssd"

test_expect_success 'comparison: generate jobspecs with comparison constraints' '
	flux submit --requires="${req_ge3000}" --dry-run hostname > job.ge3000.json &&
	flux submit --requires="${req_lt3000}" --dry-run hostname > job.lt3000.json &&
	flux submit --requires="${req_lt1000}" --dry-run hostname > job.lt1000.json &&
	flux submit --requires="${req_range}" --dry-run hostname > job.range.json &&
	flux submit --requires="${req_lt3000_ssd}" --dry-run hostname > job.lt3000-ssd.json &&
	flux submit --requires="${req_ge3000_ssd}" --dry-run hostname > job.ge3000-ssd.json
'

test_expect_success 'comparison: cpu_freq>=3000 selects node0 (3600 MHz)' '
	cat <<-EOF > cmds001 &&
	match allocate job.ge3000.json
	quit
	EOF
	${query} -L ${jgf} -f jgf -S CA -P high -F rv1_nosched -t 001.R.out < cmds001 &&
	host=$(cat 001.R.out | grep -v INFO | jq -r ".execution.nodelist[]") &&
	test "${host}" = "node0"
'

test_expect_success 'comparison: cpu_freq<3000 selects node1 (2400 MHz)' '
	cat <<-EOF > cmds002 &&
	match allocate job.lt3000.json
	quit
	EOF
	${query} -L ${jgf} -f jgf -S CA -P high -F rv1_nosched -t 002.R.out < cmds002 &&
	host=$(cat 002.R.out | grep -v INFO | jq -r ".execution.nodelist[]") &&
	test "${host}" = "node1"
'

test_expect_success 'comparison: unsatisfiable threshold fails to match' '
	cat <<-EOF > cmds003 &&
	match allocate job.lt1000.json
	quit
	EOF
	${query} -L ${jgf} -f jgf -S CA -P high -F rv1_nosched -t 003.R.out < cmds003 &&
	grep "No matching resources found" 003.R.out
'

test_expect_success 'comparison: range >=2000 and <3000 selects node1' '
	cat <<-EOF > cmds004 &&
	match allocate job.range.json
	quit
	EOF
	${query} -L ${jgf} -f jgf -S CA -P high -F rv1_nosched -t 004.R.out < cmds004 &&
	host=$(cat 004.R.out | grep -v INFO | jq -r ".execution.nodelist[]") &&
	test "${host}" = "node1"
'

test_expect_success 'comparison: <3000 combined with ssd selects node1' '
	cat <<-EOF > cmds005 &&
	match allocate job.lt3000-ssd.json
	quit
	EOF
	${query} -L ${jgf} -f jgf -S CA -P high -F rv1_nosched -t 005.R.out < cmds005 &&
	host=$(cat 005.R.out | grep -v INFO | jq -r ".execution.nodelist[]") &&
	test "${host}" = "node1"
'

test_expect_success 'comparison: >=3000 combined with ssd fails to match' '
	cat <<-EOF > cmds006 &&
	match allocate job.ge3000-ssd.json
	quit
	EOF
	${query} -L ${jgf} -f jgf -S CA -P high -F rv1_nosched -t 006.R.out < cmds006 &&
	grep "No matching resources found" 006.R.out
'

# node1 has two cores: two jobs get one core each, a third finds no match
test_expect_success 'comparison: two jobs fill the two cores of node1, third fails' '
	cat <<-EOF > cmds007 &&
	match allocate job.lt3000.json
	match allocate job.lt3000.json
	match allocate job.lt3000.json
	quit
	EOF
	${query} -L ${jgf} -f jgf -S CA -P high -F rv1_nosched -t 007.R.out < cmds007 &&
	hosts=$(grep -v INFO 007.R.out | jq -r ".execution.nodelist[]") &&
	test "$(echo "${hosts}" | sort -u)" = "node1" &&
	test "$(echo "${hosts}" | wc -l | tr -d " ")" = "2" &&
	cores=$(grep -v INFO 007.R.out | jq -r ".execution.R_lite[0].children.core" | sort | tr "\n" " ") &&
	test "${cores}" = "0 1 " &&
	grep "No matching resources found" 007.R.out
'

test_done
