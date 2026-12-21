#!/bin/sh

test_description='Test Flexible Scheduling On Medium Machine Configuration in JGF'

. $(dirname $0)/sharness.sh

cmd_dir="${SHARNESS_TEST_SRCDIR}/data/resource/commands/flexible"
exp_dir="${SHARNESS_TEST_SRCDIR}/data/resource/expected/flexible"
jgf="${SHARNESS_TEST_SRCDIR}/data/resource/jgfs/tiny.json"
grug_tiny="${SHARNESS_TEST_SRCDIR}/data/resource/grugs/tiny.graphml"
grug_small="${SHARNESS_TEST_SRCDIR}/data/resource/grugs/small.graphml"
query="../../resource/utilities/resource-query"

cmds001="${cmd_dir}/cmds01.in"
test001_desc="JGF: allocate 9 jobspecs with flexible scheduling"
test_expect_success "${test001_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds001} > cmds001 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 001.R.out < cmds001 &&
    test_cmp 001.R.out ${exp_dir}/001.R.out
'

cmds002="${cmd_dir}/cmds02.in"
test002_desc="JGF: allocate jobspecs with valid and invalid or_slots"
test_expect_success "${test002_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds002} > cmds002 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 002.R.out < cmds002 &&
    test_cmp 002.R.out ${exp_dir}/002.R.out
'

cmds003="${cmd_dir}/cmds03.in"
test003_desc="JGF: allocate jobspecs with pristine jobspec"
test_expect_success "${test003_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds003} > cmds003 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 003.R.out < cmds003 &&
    test_cmp 003.R.out ${exp_dir}/003.R.out
'

cmds004="${cmd_dir}/cmds04.in"
test004_desc="JGF: try to allocate jobspec with single slot"
test_expect_success "${test004_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds004} > cmds004 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 004.R.out < cmds004 &&
    test_cmp 004.R.out ${exp_dir}/004.R.out
'

cmds005="${cmd_dir}/cmds05.in"
test005_desc="JGF: try to allocate jobspec with or_slot count > 1"
test_expect_success "${test005_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds005} > cmds005 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 005.R.out < cmds005 &&
    test_cmp 005.R.out ${exp_dir}/005.R.out
'

cmds006="${cmd_dir}/cmds06.in"
test006_desc="JGF: try to allocate pristine jobspec with resources that don't exist"
test_expect_success "${test006_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds006} > cmds006 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible < cmds006 2>  006.R.out &&
    test_cmp 006.R.out ${exp_dir}/006.R.out
'

cmds007="${cmd_dir}/cmds07.in"
test007_desc="JGF: try to allocate jobspec with resource and or_slot siblings"
test_expect_success "${test007_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds007} > cmds007 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 007.R.out < cmds007 &&
    test_cmp 007.R.out ${exp_dir}/007.R.out
'

cmds008="${cmd_dir}/cmds08.in"
test008_desc="JGF: try to allocate jobspec with identical or_slot configurations"
test_expect_success "${test008_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds008} > cmds008 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 008.R.out < cmds008 &&
    test_cmp 008.R.out ${exp_dir}/008.R.out
'

cmds009="${cmd_dir}/cmds09.in"
test009_desc="JGF: allocate 9 jobspecs with flexible scheduling using first match"
test_expect_success "${test009_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds009} > cmds009 &&
    ${query} -L ${jgf} -f jgf -S CA -P first -T flexible -t 009.R.out < cmds009 &&
    test_cmp 009.R.out ${exp_dir}/009.R.out
'

cmds010="${cmd_dir}/cmds10.in"
test010_desc="JGF: allocate pristine jobspec with xor slots"
test_expect_success "${test010_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds010} > cmds010 &&
    ${query} -L ${jgf} -f jgf -S CA -P first -T flexible -t 010.R.out < cmds010 &&
    test_cmp 010.R.out ${exp_dir}/010.R.out
'

cmds011="${cmd_dir}/cmds11.in"
test011_desc="JGF: allocate_orelse_reserve pristine jobspec with xor slots"
test_expect_success "${test011_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds011} > cmds011 &&
    ${query} -L ${jgf} -f jgf -S CA -P first -T flexible -t 011.R.out < cmds011 &&
    test_cmp 011.R.out ${exp_dir}/011.R.out
'

cmds012="${cmd_dir}/cmds12.in"
test012_desc="JGF: allocate jobspecs with xor slots"
test_expect_success "${test012_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds012} > cmds012 &&
    ${query} -L ${jgf} -f jgf -S CA -P first -T flexible -t 012.R.out < cmds012 &&
    test_cmp 012.R.out ${exp_dir}/012.R.out
'

cmds013="${cmd_dir}/cmds13.in"
test013_desc="JGF: allocate pristine jobspecs with a single nested xor slot using high policy"
test_expect_success "${test013_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds013} > cmds013 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 013.R.out < cmds013 &&
    test_cmp 013.R.out ${exp_dir}/013.R.out
'

cmds014="${cmd_dir}/cmds14.in"
test014_desc="JGF: allocate pristine jobspecs with a single nested xor slot using first policy"
test_expect_success "${test014_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds014} > cmds014 &&
    ${query} -L ${jgf} -f jgf -S CA -P first -T flexible -t 014.R.out < cmds014 &&
    test_cmp 014.R.out ${exp_dir}/014.R.out
'

cmds015="${cmd_dir}/cmds15.in"
test015_desc="JGF: allocate xor-slot branches with different subtree prefixes using first policy"
test_expect_success "${test015_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds015} > cmds015 &&
    ${query} -L ${jgf} -f jgf -S CA -P first -T flexible -t 015.R.out < cmds015 &&
    test_cmp 015.R.out ${exp_dir}/015.R.out
'

cmds016="${cmd_dir}/cmds16.in"
test016_desc="JGF: allocate xor-slot branches with different subtree prefixes using high policy"
test_expect_success "${test016_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds016} > cmds016 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 016.R.out < cmds016 &&
    test_cmp 016.R.out ${exp_dir}/016.R.out
'

cmds017="${cmd_dir}/cmds17.in"
test017_desc="GRUG: skip unsatisfiable gpu xor branches on a gpu-free graph using low policy"
test_expect_success "${test017_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds017} > cmds017 &&
    ${query} -L ${grug_small} -f grug -S CA -P low -T flexible -t 017.R.out < cmds017 &&
    test_cmp 017.R.out ${exp_dir}/017.R.out
'

cmds018="${cmd_dir}/cmds18.in"
test018_desc="GRUG: skip unsatisfiable gpu xor branches on a gpu-free graph using first policy"
test_expect_success "${test018_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds018} > cmds018 &&
    ${query} -L ${grug_small} -f grug -S CA -P first -T flexible -t 018.R.out < cmds018 &&
    test_cmp 018.R.out ${exp_dir}/018.R.out
'

cmds019="${cmd_dir}/cmds19.in"
test019_desc="GRUG: allocate xor-slot jobspecs with count > 1 using high policy"
test_expect_success "${test019_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds019} > cmds019 &&
    ${query} -L ${grug_small} -f grug -S CA -P high -T flexible -t 019.R.out < cmds019 &&
    test_cmp 019.R.out ${exp_dir}/019.R.out
'

cmds020="${cmd_dir}/cmds20.in"
test020_desc="JGF: allocate or_slots that work in their listed order"
test_expect_success "${test020_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds020} > cmds020 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 020.R.out < cmds020 &&
    test_cmp 020.R.out ${exp_dir}/020.R.out
'

cmds021="${cmd_dir}/cmds21.in"
test021_desc="JGF: allocate or_slots with unequal counts"
test_expect_success "${test021_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds021} > cmds021 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 021.R.out < cmds021 &&
    test_cmp 021.R.out ${exp_dir}/021.R.out
'

cmds022="${cmd_dir}/cmds22.in"
test022_desc="JGF: allocate or_slots with unequal counts in reverse order"
test_expect_success "${test022_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds022} > cmds022 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 022.R.out < cmds022 &&
    test_cmp 022.R.out ${exp_dir}/022.R.out
'

cmds023="${cmd_dir}/cmds23.in"
test023_desc="JGF: allocate an or_slot whose alternatives need every socket"
test_expect_success "${test023_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds023} > cmds023 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 023.R.out < cmds023 &&
    test_cmp 023.R.out ${exp_dir}/023.R.out
'

cmds024="${cmd_dir}/cmds24.in"
test024_desc="JGF: allocate or_slots whose last alternative does not fit"
test_expect_success "${test024_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds024} > cmds024 &&
    ${query} -L ${jgf} -f jgf -S CA -P high -T flexible -t 024.R.out < cmds024 &&
    test_cmp 024.R.out ${exp_dir}/024.R.out
'

cmds025="${cmd_dir}/cmds25.in"
test025_desc="JGF: allocate or_slots whose last alternative does not fit using low policy"
test_expect_success "${test025_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds025} > cmds025 &&
    ${query} -L ${jgf} -f jgf -S CA -P low -T flexible -t 025.R.out < cmds025 &&
    test_cmp 025.R.out ${exp_dir}/025.R.out
'

cmds026="${cmd_dir}/cmds26.in"
test026_desc="JGF: allocate or_slots whose last alternative does not fit using first policy"
test_expect_success "${test026_desc}" '
    sed "s~@TEST_SRCDIR@~${SHARNESS_TEST_SRCDIR}~g" ${cmds026} > cmds026 &&
    ${query} -L ${jgf} -f jgf -S CA -P first -T flexible -t 026.R.out < cmds026 &&
    test_cmp 026.R.out ${exp_dir}/026.R.out
'

test_done
