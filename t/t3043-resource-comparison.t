#!/bin/sh

test_description='Test numeric comparison constraints in resource matching'

. $(dirname $0)/sharness.sh

query="../../resource/utilities/resource-query"
jgf="${SHARNESS_TEST_SRCDIR}/data/resource/jgfs/cpu_freq_compare.json"

# node0: cpu_freq=3600 MHz; node1: cpu_freq=2400 MHz, ssd
c_ge3000='{"ge":[{"property":"cpu_freq","value":3000}]}'
c_lt3000='{"lt":[{"property":"cpu_freq","value":3000}]}'
c_lt1000='{"lt":[{"property":"cpu_freq","value":1000}]}'
c_range='{"and":[{"ge":[{"property":"cpu_freq","value":2000}]},{"lt":[{"property":"cpu_freq","value":3000}]}]}'
c_lt3000_ssd='{"and":[{"lt":[{"property":"cpu_freq","value":3000}]},{"properties":["ssd"]}]}'
c_ge3000_ssd='{"and":[{"ge":[{"property":"cpu_freq","value":3000}]},{"properties":["ssd"]}]}'

c_p_lt400='{"lt":[{"property":"power","value":400}]}'
c_p_ge400='{"ge":[{"property":"power","value":400}]}'

test_expect_success 'comparison: generate jobspecs with comparison constraints' '
	flux submit --setattr=system.constraints="${c_ge3000}" --dry-run hostname > job.ge3000.json &&
	flux submit --setattr=system.constraints="${c_lt3000}" --dry-run hostname > job.lt3000.json &&
	flux submit --setattr=system.constraints="${c_lt1000}" --dry-run hostname > job.lt1000.json &&
	flux submit --setattr=system.constraints="${c_range}" --dry-run hostname > job.range.json &&
	flux submit --setattr=system.constraints="${c_lt3000_ssd}" --dry-run hostname > job.lt3000-ssd.json &&
	flux submit --setattr=system.constraints="${c_ge3000_ssd}" --dry-run hostname > job.ge3000-ssd.json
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

#
# R round-trip (rv1exec reader)
#
# R's `properties` map is name -> rank idset, so the value slot is taken by
# the ranks and there is nowhere to put a property value. Fluxion's rlite
# writer folds it into the name instead -- `power` + `450` -> `power=450`.
# The cases above load a JGF, where the value lives in the vertex metadata
# and survives untouched; these load an R, which is what a nested instance
# gets with the default rv1_nosched.
#

test_expect_success 'rv1exec: R carries property values as name=value' '
	flux R encode --hosts="node[0-1]" --cores=0-1 \
		--property="power=450:0" --property="power=300:1" \
		--property="ssd:1" > power.R.json &&
	jq -e ".execution.properties | has(\"power=450\") and has(\"power=300\")" \
		power.R.json
'

test_expect_success 'rv1exec: generate jobspecs for the R round-trip' '
	flux submit --setattr=system.constraints="${c_p_lt400}" --dry-run hostname > job.p-lt400.json &&
	flux submit --setattr=system.constraints="${c_p_ge400}" --dry-run hostname > job.p-ge400.json &&
	flux submit -N2 --requires=power --dry-run hostname > job.p-present.json &&
	flux submit --requires=ssd --dry-run hostname > job.ssd.json
'

# allocate job.$1.json against the rv1exec R; echo the nodes, or "none"
rv1exec_match() {
	cat <<-EOF > cmds.$1
	match allocate job.$1.json
	quit
	EOF
	${query} -L power.R.json -f rv1exec -S CA -P high -F rv1_nosched \
		-t $1.R.out < cmds.$1 > /dev/null &&
	if grep -q "No matching resources found" $1.R.out; then
		echo none
	else
		grep -v INFO $1.R.out | jq -r ".execution.nodelist[]"
	fi
}

test_expect_success 'rv1exec: power<400 selects node1 (300 W)' '
	test "$(rv1exec_match p-lt400)" = "node1"
'

test_expect_success 'rv1exec: power>=400 selects node0 (450 W)' '
	test "$(rv1exec_match p-ge400)" = "node0"
'

# RFC 31: `properties` tests presence only, whether or not there is a value
test_expect_success 'rv1exec: properties:[power] matches both nodes' '
	test "$(rv1exec_match p-present)" = "node[0-1]"
'

test_expect_success 'rv1exec: a valueless property still matches' '
	test "$(rv1exec_match ssd)" = "node1"
'

# Same guards as set-property (resource/modules/resource.cpp), so the two
# directions agree: split on the first = only, and a leading or trailing =
# is not a split at all. get-property prints one "key=value" line per entry.
test_expect_success 'rv1exec: name=value splits on the first = only' '
	flux R encode --hosts=node0 --cores=0-1 \
		--property="power=450:0" --property="ssd:0" \
		--property="badprop=1=class=random:0" \
		--property="=450:0" --property="power=:0" > edge.R.json &&
	cat <<-EOF > cmds.edge &&
	get-property /cluster0/node0
	quit
	EOF
	${query} -L edge.R.json -f rv1exec -S CA -P high < cmds.edge > edge.out &&
	cat <<-EOF > edge.expected &&
	=450=
	badprop=1=class=random
	power=450
	power==
	ssd=
	EOF
	test_cmp edge.expected edge.out
'

test_done
