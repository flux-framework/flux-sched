#!/bin/sh

test_description='Test RFC 20 task slot output of resource-query

Check that a jobspec with more than one task slot label gets RFC 20
slots and nslots in R for the task slots the matcher selected, with
both traversers and in every RV1 match format, and that update replays
them.
'

. $(dirname $0)/sharness.sh

jobspecs="${SHARNESS_TEST_SRCDIR}/data/resource/jobspecs/rfc20-slots"
rv1exec="${SHARNESS_TEST_SRCDIR}/data/resource/rv1exec/tiny_rv1exec.json"
jgf="${SHARNESS_TEST_SRCDIR}/data/resource/jgfs/tiny.json"
rabbit_jgf="${SHARNESS_TEST_SRCDIR}/data/resource/jgfs/rabbit.json"
query="../../resource/utilities/resource-query"

# Usage: rq FORMAT TRAVERSER CMDS... (one command per argument)
# Run resource-query on 2 nodes with 16 cores and 4 gpus each and print
# the R of each match, one per line.
rq () {
	fmt=$1 && trav=$2 && shift 2 &&
	for c in "$@"; do echo "$c"; done >cmds &&
	echo quit >>cmds &&
	${query} -L ${rv1exec} -f rv1exec -S CA -P high -T ${trav} \
	    -F ${fmt} <cmds >rq.out 2>rq.err &&
	grep "^{" rq.out
}

test_expect_success 'xor: the gpu alternative gets gpu_opt groups' '
	rq rv1_nosched flexible "match allocate ${jobspecs}/xor.yaml" >xor.R &&
	jq -e ".execution.nslots == 2" xor.R &&
	jq -e ".execution.R_lite == [{\"rank\":\"1\",
	    \"children\":{\"core\":\"12-15\",\"gpu\":\"2-3\"},
	    \"slots\":[{\"label\":\"gpu_opt\",\"count\":1,\"core\":\"12-13\",\"gpu\":\"2\"},
		{\"label\":\"gpu_opt\",\"count\":1,\"core\":\"14-15\",\"gpu\":\"3\"}]}]" xor.R
'
test_expect_success 'xor: the cpu alternative is used when gpus are gone' '
	m="match allocate ${jobspecs}/xor.yaml" &&
	rq rv1_nosched flexible "$m" "$m" "$m" "$m" "$m" >xor5.R &&
	test $(wc -l <xor5.R) -eq 5 &&
	tail -1 xor5.R >last.R &&
	jq -e ".execution.R_lite == [{\"rank\":\"1\",
	    \"children\":{\"core\":\"4-7\"},
	    \"slots\":[{\"label\":\"cpu_opt\",\"count\":1,\"core\":\"4-5\"},
		{\"label\":\"cpu_opt\",\"count\":1,\"core\":\"6-7\"}]}]" last.R &&
	jq -e ".execution.nslots == 2" last.R
'
test_expect_success 'xor: a failed first variant leaves no groups behind' '
	m="match allocate ${jobspecs}/xor.yaml" &&
	rq rv1_nosched flexible "$m" "$m" \
	    "match allocate ${jobspecs}/xor-2node.yaml" >partial.R &&
	tail -1 partial.R >p.R &&
	jq -e "[.execution.R_lite[].slots[].label] | unique == [\"cpu_opt\"]" p.R &&
	jq -e ".execution.nslots == 4" p.R
'
test_expect_success 'equal groups on two ranks compress into one entry' '
	rq rv1_nosched flexible "match allocate ${jobspecs}/xor-2node.yaml" >two.R &&
	jq -e ".execution.R_lite | length == 1" two.R &&
	jq -e ".execution.R_lite[0].rank == \"0-1\"" two.R &&
	jq -e ".execution.nslots == 4" two.R
'
test_expect_success 'or: a mixture keeps each group with its own ids' '
	rq rv1_nosched flexible "match allocate ${jobspecs}/or-mix.yaml" >or.R &&
	jq -e ".execution.nslots == 3" or.R &&
	jq -e "[.execution.R_lite[0].slots[] | .core] == [\"10-11\",\"12-13\",\"14-15\"]" or.R
'
test_expect_success 'exclusive surplus stays in children only' '
	rq rv1_nosched flexible "match allocate ${jobspecs}/xor-exclusive.yaml" >x.R &&
	jq -e ".execution.R_lite[0].children == {\"core\":\"0-15\",\"gpu\":\"0-3\"}" x.R &&
	jq -e ".execution.R_lite[0].slots ==
	    [{\"label\":\"gpu_opt\",\"count\":1,\"core\":\"14-15\",\"gpu\":\"3\"}]" x.R &&
	jq -e ".execution.nslots == 1" x.R
'
test_expect_success 'simple traverser emits groups of task-named slots' '
	rq rv1_nosched simple "match allocate ${jobspecs}/simple-two-labels.yaml" >s.R &&
	jq -e ".execution.nslots == 4" s.R &&
	jq -e ".execution.R_lite[0].slots ==
	    [{\"label\":\"a\",\"count\":1,\"core\":\"10-12\",\"gpu\":\"2\"},
	     {\"label\":\"a\",\"count\":1,\"core\":\"13-15\",\"gpu\":\"3\"}]" s.R
'
test_expect_success 'a structural resource prefix is not a task slot' '
	cat >cmds <<-EOF &&
	match allocate ${jobspecs}/xor-socket-prefix.yaml
	quit
	EOF
	${query} -L ${jgf} -f jgf -S CA -P high -T flexible -F rv1_nosched \
	    <cmds | grep "^{" >sock.R &&
	jq -e ".execution.nslots == 2" sock.R &&
	jq -e "[.execution.R_lite[0].slots[].label] == [\"cpu_opt\",\"cpu_opt\"]" sock.R
'
# Under node exclusivity every socket of the node is in R, but only the
# slots of the selected socket are task slots.
sock_rq () {
	policy=$1 && jobspec=$2 &&
	printf "match allocate %s\nquit\n" ${jobspecs}/${jobspec} >cmds &&
	${query} -L ${jgf} -f jgf -S CA -P ${policy} -T flexible \
	    -F rv1_nosched <cmds | grep "^{"
}
test_expect_success 'node exclusive policy: slots only on the selected socket' '
	sock_rq hinodex xor-socket-prefix.yaml >sock-hinodex.R &&
	jq -e ".execution.R_lite[0].children.core == \"0-35\"" sock-hinodex.R &&
	jq -e ".execution.nslots == 2" sock-hinodex.R &&
	jq -e "[.execution.R_lite[0].slots[].core] == [\"32-33\",\"34-35\"]" \
	    sock-hinodex.R
'
test_expect_success 'exclusive node: slots only on the selected socket' '
	sock_rq high xor-socket-exclusive.yaml >sock-excl.R &&
	jq -e ".execution.R_lite[0].children.core == \"0-35\"" sock-excl.R &&
	jq -e ".execution.nslots == 2" sock-excl.R &&
	jq -e "[.execution.R_lite[0].slots[].core] == [\"32-33\",\"34-35\"]" \
	    sock-excl.R
'
test_expect_success 'node exclusive policy: one task label counts selected slots' '
	sock_rq hinodex xor-socket-one-label.yaml >sock-one.R &&
	jq -e ".execution.R_lite[0].children.core == \"0-35\"" sock-one.R &&
	jq -e ".execution.nslots == 2" sock-one.R &&
	jq -e ".execution.R_lite[0] | has(\"slots\") | not" sock-one.R
'
test_expect_success 'a single task label emits nslots but no slots' '
	rq rv1_nosched flexible "match allocate ${jobspecs}/single-label.yaml" >one.R &&
	jq -e ".execution.nslots == 2" one.R &&
	jq -e ".execution.R_lite[0] | has(\"slots\") | not" one.R
'
test_expect_success 'a single task label with xor alternatives emits nslots' '
	rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/xor-one-label.yaml" >xor1.R &&
	jq -e ".execution.nslots == 2" xor1.R &&
	jq -e ".execution.R_lite[0] | has(\"slots\") | not" xor1.R
'
test_expect_success 'update keeps the nslots of R without slots' '
	rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/single-label.yaml" >one-orig.R &&
	jq -e ".execution.nslots == 2" one-orig.R &&
	rq rv1_nosched flexible "update allocate rv1exec one-orig.R 7 0 3600" \
	    >one-replay.R &&
	jq -e ".execution.nslots == 2" one-replay.R
'
# TEMPORARY (flux-framework/flux-core#7523): the job shell needs a task
# on every rank, so nslots is omitted when a rank holds no task slot,
# e.g. the storage node here. Expect nslots == 1 once that is fixed.
test_expect_success 'no nslots when a rank of R holds no task slot' '
	cat >cmds.rabbit <<-EOF &&
	match allocate ${jobspecs}/rabbit-exclusive.yaml
	quit
	EOF
	${query} -L ${rabbit_jgf} -f jgf -S CA -P high -F rv1_nosched \
	    <cmds.rabbit >rabbit.out &&
	grep "^{" rabbit.out >rabbit.R &&
	jq -e ".execution.R_lite | length == 2" rabbit.R &&
	jq -e ".execution | has(\"nslots\") | not" rabbit.R
'
test_expect_success 'simple traverser rejects sibling slots' '
	test_must_fail rq rv1_nosched simple \
	    "match allocate ${jobspecs}/or-siblings.yaml" &&
	grep "sibling slots, which only the flexible traverser supports" rq.err &&
	test_must_fail rq rv1_nosched simple \
	    "match allocate ${jobspecs}/or-siblings-one-label.yaml" &&
	grep "sibling slots, which only the flexible traverser supports" rq.err
'
test_expect_success 'flexible traverser accepts sibling slots' '
	rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/or-siblings.yaml" >sib.R &&
	jq -e ".execution.nslots == 2" sib.R &&
	rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/or-siblings-one-label.yaml" >sib1.R &&
	jq -e ".execution.nslots == 2" sib1.R
'
test_expect_success 'sibling slots with different counts are rejected' '
	test_must_fail rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/or-counts-3-2.yaml" &&
	grep "sibling slots must request the same count: .a. requests 3, .b. requests 2" rq.err &&
	test_must_fail rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/or-counts-1-2.yaml" &&
	grep "sibling slots must request the same count: .a. requests 1, .b. requests 2" rq.err &&
	test_must_fail rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/or-counts-range.yaml" &&
	grep "sibling slots must request the same count: .a. requests 1-4, .b. requests 1-2" rq.err
'
test_expect_success 'a rejected exclusive jobspec does not make later jobs exclusive' '
	m="match allocate ${jobspecs}/single-label.yaml" &&
	rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/or-counts-exclusive.yaml" "$m" "$m" \
	    >after-reject.R &&
	grep "sibling slots must request the same count" rq.err &&
	test $(wc -l <after-reject.R) -eq 2 &&
	jq -s -e "map(.execution.R_lite[0].children) ==
	    [{\"core\":\"12-15\"},{\"core\":\"8-11\"}]" after-reject.R
'
test_expect_success 'sibling slots with equal count ranges are accepted' '
	rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/or-counts-range-equal.yaml" >range.R &&
	jq -e ".execution.nslots == 4" range.R
'
test_expect_success 'sibling slots with equal counts written differently are accepted' '
	rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/or-counts-fixed-equal.yaml" >fixed.R &&
	jq -e ".execution.nslots == 2" fixed.R
'
# TEMPORARY (flux-framework/flux-core#7523): RFC 20 allows slots: [] for a
# rank with no task slot, but the job shell needs a task on every rank.
test_expect_success 'an alternative that no task names is rejected' '
	test_must_fail rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/or-unnamed-alternative.yaml" &&
	grep "slot alternatives must all be named by jobspec tasks" rq.err &&
	test_must_fail rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/xor-unnamed-alternative.yaml" &&
	grep "slot alternatives must all be named by jobspec tasks" rq.err
'
test_expect_success 'one task label with an unnamed alternative is allowed' '
	rq rv1_nosched flexible \
	    "match allocate ${jobspecs}/xor-one-label.yaml" >unnamed1.R &&
	jq -e ".execution.R_lite[0] | has(\"slots\") | not" unnamed1.R
'
test_expect_success 'a rank without a task slot fails the match' '
	cat >cmds.rabbit2 <<-EOF &&
	match allocate ${jobspecs}/rabbit-two-labels.json
	quit
	EOF
	${query} -L ${rabbit_jgf} -f jgf -S CA -P high -T flexible \
	    -F rv1_nosched <cmds.rabbit2 >rabbit2.out 2>rabbit2.err &&
	test_must_fail grep "^{" rabbit2.out &&
	grep "a rank of the allocation holds no task slot" rabbit2.err
'
test_expect_success 'a task slot containing a socket is rejected' '
	rq rv1_nosched flexible "match allocate ${jobspecs}/unsupported-socket.yaml" \
	    "match allocate ${jobspecs}/xor.yaml" >u.R &&
	grep "task slot .gpu_opt. contains socket" rq.err &&
	test $(wc -l <u.R) -eq 1 &&
	jq -e ".execution.R_lite[0].children == {\"core\":\"12-15\",\"gpu\":\"2-3\"}" u.R
'
test_expect_success 'all RV1 formats carry the same execution slots' '
	for fmt in rv1_nosched rv1 rv1_shorthand; do
		rq $fmt flexible "match allocate ${jobspecs}/xor-2node.yaml" >$fmt.R &&
		jq -c "[.execution.R_lite, .execution.nslots]" $fmt.R >$fmt.exec ||
		return 1
	done &&
	test_cmp rv1_nosched.exec rv1.exec &&
	test_cmp rv1_nosched.exec rv1_shorthand.exec &&
	jq -e ".scheduling" rv1.R >/dev/null &&
	jq -e "has(\"scheduling\") | not" rv1_nosched.R
'
test_expect_success 'find after a match emits no slots' '
	rq rv1_nosched flexible "match allocate ${jobspecs}/xor.yaml" \
	    "find status=up" >find.R &&
	tail -1 find.R >f.R &&
	jq -e ".execution | has(\"nslots\") | not" f.R &&
	jq -e "[.execution.R_lite[] | has(\"slots\")] | any | not" f.R
'
test_expect_success 'satisfiability and reservation keep the slot state clean' '
	m="match allocate ${jobspecs}/xor-2node.yaml" &&
	rq rv1_nosched flexible "match satisfiability ${jobspecs}/xor.yaml" \
	    "$m" "$m" "$m" "$m" \
	    "match allocate_orelse_reserve ${jobspecs}/xor-2node.yaml" \
	    "match allocate ${jobspecs}/single-label.yaml" >res.R &&
	sed -n 5p res.R >reserved.R &&
	jq -e ".execution.starttime == 3600" reserved.R &&
	jq -e "[.execution.R_lite[].slots[].label] | unique == [\"gpu_opt\"]" \
	    reserved.R &&
	jq -e ".execution.nslots == 4" reserved.R
'
test_expect_success 'update replays slots into a fresh graph' '
	rq rv1_nosched flexible "match allocate ${jobspecs}/xor-2node.yaml" >orig.R &&
	rq rv1_nosched flexible "update allocate rv1exec orig.R 7 0 3600" \
	    "match allocate ${jobspecs}/xor-2node.yaml" >replay.R &&
	head -1 replay.R >replayed.R &&
	jq -c .execution orig.R >orig.exec &&
	jq -c .execution replayed.R >replayed.exec &&
	test_cmp orig.exec replayed.exec &&
	tail -1 replay.R >next.R &&
	jq -e ".execution.R_lite[0].children == {\"core\":\"8-11\",\"gpu\":\"0-1\"}" next.R
'
test_expect_success 'update keeps an imported group partition' '
	jq -c ".execution.R_lite[0].slots =
	    [{\"label\":\"gpu_opt\",\"count\":2,\"core\":\"12-15\",\"gpu\":\"2-3\"}]" \
	    orig.R >count2.R &&
	rq rv1_nosched flexible "update allocate rv1exec count2.R 7 0 3600" >c2.R &&
	jq -e ".execution.R_lite[0].slots ==
	    [{\"label\":\"gpu_opt\",\"count\":2,\"core\":\"12-15\",\"gpu\":\"2-3\"}]" c2.R &&
	jq -e ".execution.nslots == 4" c2.R
'
for bad in "nslots=5" \
	   "R_lite[0].slots[0].core=\"0-1\"" \
	   "R_lite[0].slots[1].core=\"12-13\"" \
	   "R_lite[0].slots[0].count=0" \
	   "R_lite[0].slots[0].count=3"; do
	test_expect_success "update rejects invalid slots: $bad" '
		jq -c ".execution.'"$bad"'" orig.R >bad.R &&
		rq rv1_nosched flexible "update allocate rv1exec bad.R 7 0 3600" \
		    "match allocate ${jobspecs}/xor-2node.yaml" >bad.out &&
		grep "invalid RFC 20 slots" rq.err &&
		test $(wc -l <bad.out) -eq 1 &&
		jq -e ".execution.R_lite[0].children ==
		    {\"core\":\"12-15\",\"gpu\":\"2-3\"}" bad.out
	'
done
test_expect_success 'update rejects a slot group with an empty label' '
	jq -c ".execution.R_lite[0].slots[0].label = \"\"" orig.R >nolabel.R &&
	jq -e ".execution.R_lite[0].slots[0].label == \"\"" nolabel.R &&
	rq rv1_nosched flexible "update allocate rv1exec nolabel.R 7 0 3600" \
	    "match allocate ${jobspecs}/xor-2node.yaml" >nolabel.out &&
	grep "invalid RFC 20 slots" rq.err &&
	test $(wc -l <nolabel.out) -eq 1
'
test_expect_success 'update rejects nslots above INT_MAX without slots' '
	jq -c "del(.execution.R_lite[0].slots) | .execution.nslots = 2147483648" \
	    orig.R >bignslots.R &&
	rq rv1_nosched flexible "update allocate rv1exec bignslots.R 7 0 3600" \
	    "match allocate ${jobspecs}/xor-2node.yaml" >bignslots.out &&
	grep "invalid RFC 20 slots" rq.err &&
	test $(wc -l <bignslots.out) -eq 1
'
test_expect_success 'update rejects slots on only some entries' '
	cat >partial-slots.R <<-EOF &&
	{"version": 1, "execution": {"R_lite": [
	  {"rank": "0", "children": {"core": "0-1"},
	   "slots": [{"label": "a", "count": 1, "core": "0-1"}]},
	  {"rank": "1", "children": {"core": "0-1"}}],
	 "nodelist": ["node[0-1]"], "starttime": 0, "expiration": 3600}}
	EOF
	rq rv1_nosched flexible "update allocate rv1exec partial-slots.R 7 0 3600" \
	    "match allocate ${jobspecs}/xor-2node.yaml" >ps.out &&
	grep "every R_lite entry or none" rq.err &&
	test $(wc -l <ps.out) -eq 1
'
test_expect_success 'update of R without slots is unchanged' '
	rq rv1_nosched flexible "match allocate ${jobspecs}/single-label.yaml" >plain.R &&
	rq rv1_nosched flexible "update allocate rv1exec plain.R 7 0 3600" >plain2.R &&
	jq -c .execution plain.R >p1 &&
	jq -c .execution plain2.R >p2 &&
	test_cmp p1 p2
'

test_done
