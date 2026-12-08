#!/bin/sh

###############################################################
# Copyright 2017 Lawrence Livermore National Security, LLC
# and Flux developers.
#
# This file is part of the Flux resource manager framework.
# For details, see https://github.com/flux-framework.
#
# SPDX-License-Identifier: LGPL-3.0-only
###############################################################

test_description='Test the jobspec parsing library'

. `dirname $0`/sharness.sh

validate="${SHARNESS_BUILD_DIRECTORY}/resource/libjobspec/flux-jobspec-validate"
data_dir="data/resource/jobspecs/validation"

# Check that the valid jobspecs all pass
for jobspec in ${SHARNESS_TEST_SRCDIR}/${data_dir}/valid/*.yaml; do
    testname=`basename $jobspec`
    test_expect_success $testname "$validate $jobspec"
done

# Track known failures to parse valid jobspec examples from RFC 14
for jobspec in ${SHARNESS_TEST_SRCDIR}/${data_dir}/xfail/*.yaml; do
    testname=`basename $jobspec`
    test_expect_failure $testname "$validate $jobspec"
done

# Check that the invalid jobspec all fail
for jobspec in ${SHARNESS_TEST_SRCDIR}/${data_dir}/invalid/*.yaml; do
    testname=`basename $jobspec`
    test_expect_success $testname "test_must_fail $validate $jobspec"
done

test_done
