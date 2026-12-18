#!/bin/sh

test_description='Run XOR alternative task commands with Fluxion RFC 20 slots

Submit one jobspec with a gpu_opt and a cpu_opt task slot alternative
to instances with and without GPUs, and check that the scheduler emits
RFC 20 slots for the chosen alternative, that the job shell runs the
command bound to it with the expected number of tasks, and that the
placement survives a scheduler reload.
'

. `dirname $0`/sharness.sh

jobspec_src="${SHARNESS_TEST_SRCDIR}/data/resource/jobspecs/rfc20-slots/xor-gpu-cpu.json"

export FLUX_SCHED_MODULE=none
test_under_flux 1

# Return 0 if the job shell in PATH places tasks with RFC 20 slots in R
shell_has_slots () {
	flux R encode -r 0 -c 0-1 | \
	    jq -c ".execution.R_lite[0].slots = [
		{\"label\": \"a\", \"count\": 1, \"core\": \"0\"},
		{\"label\": \"b\", \"count\": 1, \"core\": \"1\"}]" >R.probe &&
	flux run --dry-run -n1 hostname >probe-base.json &&
	jq ".tasks = [
		{\"command\": [\"/bin/echo\", \"A\"], \"slot\": \"a\",
		 \"count\": {\"per_slot\": 1}},
		{\"command\": [\"/bin/echo\", \"B\"], \"slot\": \"b\",
		 \"count\": {\"per_slot\": 1}}]
		| .attributes.system.\"alloc-bypass\".R = $(cat R.probe)" \
	    probe-base.json >probe.json &&
	id=$(flux job submit probe.json) &&
	flux job attach $id >probe.out 2>&1
	grep -q -x A probe.out && grep -q -x B probe.out
}
flux jobtap load alloc-bypass.so
if shell_has_slots >/dev/null 2>&1; then
	test_set_prereq SHELL_SLOTS
else
	say "job shell does not support RFC 20 slots: skipping job execution tests"
fi
flux jobtap remove alloc-bypass.so

# Make a jobspec from flux submit --dry-run, so it has the system
# attributes of a real job, with the resources and tasks of the fixture.
test_expect_success 'create the xor jobspec' '
	flux submit --dry-run /bin/true >base.json &&
	jq --slurpfile f ${jobspec_src} \
	    ".resources = \$f[0].resources | .tasks = \$f[0].tasks" \
	    base.json >xor.json &&
	jq -e ".tasks | length == 2" xor.json
'

# R with one node, cores 0-3 and gpus 0-1, or no gpus
test_expect_success 'create gpu and cpu-only resource sets' '
	flux R encode -r 0 -c 0-3 -g 0-1 -H $(hostname) >R.gpu &&
	flux R encode -r 0 -c 0-3 -H $(hostname) >R.cpu
'

# Usage: slot_cpus R INDEX
# Print the sierra cpus (4 per core) of the cores of slot group INDEX
slot_cpus () {
	jq -r ".execution.R_lite[0].slots[$2].core" $1 | \
	    awk -F- "{ lo = \$1; hi = (NF > 1) ? \$2 : \$1;
		printf \"%d-%d\n\", lo * 4, hi * 4 + 3 }"
}

# load_fluxion R format
load_fluxion () {
	flux module remove -f sched-fluxion-qmanager &&
	flux module remove -f sched-fluxion-resource &&
	flux resource reload $1 &&
	cat >config.toml <<-EOT &&
	[sched-fluxion-resource]
	match-format = "$2"
	match-policy = "high"
	traverser = "flexible"
	EOT
	flux config load config.toml &&
	load_resource &&
	load_qmanager_sync
}

# check_job jobid label nslots ntasks
check_job () {
	flux job attach $1 >$1.out 2>&1 &&
	flux job info $1 R >$1.R &&
	test_debug "cat $1.R; cat $1.out" &&
	jq -e ".execution.nslots == $3" $1.R &&
	jq -e "[.execution.R_lite[].slots[] | .label] | unique == [\"$2\"]" $1.R &&
	jq -e "[.execution.R_lite[].slots[].count] | add == $3" $1.R
}

for fmt in rv1_nosched rv1 rv1_shorthand; do
	test_expect_success "$fmt: load fluxion on gpu resources" '
		load_fluxion R.gpu '$fmt'
	'
	test_expect_success SHELL_SLOTS "$fmt: gpu instance runs gpu_opt tasks" '
		id=$(flux job submit xor.json) &&
		check_job $id gpu_opt 2 4 &&
		test $(grep -c -x RAN_GPU_OPT $id.out) -eq 4 &&
		test $(grep -c -x RAN_CPU_OPT $id.out) -eq 0 &&
		jq -e ".execution.R_lite[0].slots ==
		    [{\"label\":\"gpu_opt\",\"count\":1,\"core\":\"2-3\",\"gpu\":\"1\"},
		     {\"label\":\"gpu_opt\",\"count\":1,\"core\":\"0-1\",\"gpu\":\"0\"}]
		    or .execution.R_lite[0].slots ==
		    [{\"label\":\"gpu_opt\",\"count\":1,\"core\":\"0-1\",\"gpu\":\"0\"},
		     {\"label\":\"gpu_opt\",\"count\":1,\"core\":\"2-3\",\"gpu\":\"1\"}]" \
		    $id.R
	'
	test_expect_success SHELL_SLOTS "$fmt: R from the gpu run has no cpu_opt groups" '
		id=$(flux job last) &&
		jq -e "[.execution.R_lite[].slots[] | select(.label == \"cpu_opt\")]
		    | length == 0" $id.R
	'
	test_expect_success "$fmt: load fluxion on cpu-only resources" '
		load_fluxion R.cpu '$fmt'
	'
	test_expect_success SHELL_SLOTS "$fmt: cpu-only instance runs cpu_opt tasks" '
		id=$(flux job submit xor.json) &&
		check_job $id cpu_opt 2 2 &&
		test $(grep -c -x RAN_CPU_OPT $id.out) -eq 2 &&
		test $(grep -c -x RAN_GPU_OPT $id.out) -eq 0 &&
		jq -e "[.execution.R_lite[0].slots[].core] | sort == [\"0-1\",\"2-3\"]" \
		    $id.R
	'
done

test_expect_success SHELL_SLOTS 'the submitted jobspec was not rewritten' '
	id=$(flux job last) &&
	flux job info $id jobspec >js.out &&
	jq -e ".tasks == $(jq -c .tasks xor.json)" js.out
'

# The sierra topology has 4 PUs per core, so cores 0-1 are cpus 0-7.
# Only use dry-run affinity, since the host may not have those cpus.
sierra_xml="${SHARNESS_TEST_SRCDIR}/data/hwloc-data/001N/sierra/sierra.xml"
cat >affinity.sh <<-'EOF'
#!/bin/sh
flux module remove -f sched-simple 2>/dev/null
flux R encode -r 0 -c 0-3 -H $(hostname) >R.aff &&
flux resource reload R.aff &&
cat >aff.toml <<-EOT &&
[sched-fluxion-resource]
match-format = "rv1_nosched"
match-policy = "high"
traverser = "flexible"
EOT
flux config load aff.toml &&
flux module load sched-fluxion-resource &&
flux module load sched-fluxion-qmanager &&
id=$(flux job submit xor-affinity.json) &&
flux job attach $id &&
flux job info $id R >aff.R
EOF
chmod +x affinity.sh
test_expect_success SHELL_SLOTS 'cpu-affinity binds tasks to their slot cores' '
	jq ".attributes.system.shell.options.\"cpu-affinity\" =
	    \"dry-run,per-task\"" xor.json >xor-affinity.json &&
	FLUX_HWLOC_XMLFILE=${sierra_xml} FLUX_HWLOC_XMLFILE_NOT_THISSYSTEM=1 \
	    flux start -s1 ./affinity.sh >aff.out 2>&1 &&
	test_debug "cat aff.out aff.R" &&
	test $(grep -c -x RAN_CPU_OPT aff.out) -eq 2 &&
	grep -o "task [0-9]*: cpus: .*" aff.out | sort >aff.cpus &&
	slot_cpus aff.R 0 >c0 &&
	slot_cpus aff.R 1 >c1 &&
	cat >aff.expected <<-EOT &&
	task 0: cpus: $(cat c0)
	task 1: cpus: $(cat c1)
	EOT
	sort aff.expected >aff.expected.sorted &&
	test_cmp aff.expected.sorted aff.cpus
'

test_expect_success 'a single task label emits nslots but no slots' '
	load_fluxion R.gpu rv1_nosched &&
	id=$(flux submit -n1 -c2 true) &&
	flux job wait-event $id clean &&
	flux job info $id R >single.R &&
	jq -e ".execution.R_lite[0] | has(\"slots\") | not" single.R &&
	jq -e ".execution.nslots == 1" single.R
'

test_expect_success 'task slots containing sockets are rejected' '
	jq ".resources[0].with[0].with = [{\"type\": \"socket\", \"count\": 1,
	    \"with\": [{\"type\": \"core\", \"count\": 1}]}]" xor.json >unsup.json &&
	id=$(flux job submit unsup.json) &&
	flux job wait-event -t 30 $id exception >unsup.exc &&
	test_debug "cat unsup.exc" &&
	grep "match error" unsup.exc &&
	flux dmesg | grep "task slot .gpu_opt. contains socket"
'
test_expect_success 'resources remain usable after the rejected job' '
	id=$(flux job submit xor.json) &&
	flux job wait-event -t 30 $id clean &&
	flux job info $id R | jq -e ".execution.nslots == 2"
'

for fmt in rv1_nosched rv1; do
	test_expect_success SHELL_SLOTS "$fmt: slots and nslots survive a scheduler reload" '
		load_fluxion R.gpu '$fmt' &&
		jq ".tasks[0].command = [\"sleep\", \"inf\"] |
		    .tasks[1].command = [\"sleep\", \"inf\"]" xor.json >sleep.json &&
		id=$(flux job submit sleep.json) &&
		test_when_finished "flux cancel $id; flux job wait-event -t 30 $id clean" &&
		flux job wait-event -t 30 $id start &&
		flux job info $id R >before.R &&
		flux module remove sched-fluxion-qmanager &&
		reload_resource &&
		load_qmanager_sync &&
		state=$(flux jobs -n -o {state} $id) &&
		test $state = RUN &&
		# For a job it already holds, the update RPC returns the R
		# that the resource module stored when it replayed the job.
		flux ion-resource update before.R $(flux job id --to=dec $id) \
		    >upd.out &&
		test_debug "cat upd.out" &&
		sed -n "/^UPDATED RESOURCES:/{n;p}" upd.out >after.R &&
		jq -e ".execution.nslots == 2" after.R &&
		jq -e ".execution.R_lite == $(jq -c .execution.R_lite before.R)" after.R
	'
done

test_expect_success 'update RPC replays slots and rejects malformed slots' '
	load_fluxion R.gpu rv1_nosched &&
	cat >slots.R <<-EOF &&
	{"version": 1, "execution": {"R_lite": [
	  {"rank": "0", "children": {"core": "0-3", "gpu": "0-1"},
	   "slots": [{"label": "gpu_opt", "count": 2, "core": "0-3", "gpu": "0-1"}]}],
	 "nodelist": ["$(hostname)"], "nslots": 2, "starttime": 0, "expiration": 3600}}
	EOF
	jq -c ".execution.nslots = 3" slots.R >bad-slots.R &&
	test_must_fail flux ion-resource update bad-slots.R 100 2>bad-upd.err &&
	flux dmesg | grep "nslots does not equal the number of slots" &&
	flux ion-resource update slots.R 101 >upd.out &&
	test_debug "cat upd.out" &&
	grep -q "gpu_opt" upd.out &&
	grep -q "\"count\": *2" upd.out &&
	flux ion-resource update slots.R 101 >upd2.out &&
	flux ion-resource cancel 101 &&
	id=$(flux job submit xor.json) &&
	flux job wait-event -t 30 $id clean &&
	flux job info $id R | jq -e ".execution.nslots == 2"
'

test_expect_success 'remove fluxion modules' '
	flux module remove -f sched-fluxion-qmanager &&
	flux module remove -f sched-fluxion-resource
'

test_done
