#!/usr/bin/env bash

## GETS THE CURRENT MODULE ROOT DIRECTORY
MOD_RANDOM_ENCHANTS_ENHANCED_ROOT="$( cd "$( dirname "${BASH_SOURCE[0]}" )/" && pwd )"

source $MOD_RANDOM_ENCHANTS_ENHANCED_ROOT"/conf/conf.sh.dist"

if [ -f $MOD_RANDOM_ENCHANTS_ENHANCED_ROOT"/conf/conf.sh" ]; then
    source $MOD_RANDOM_ENCHANTS_ENHANCED_ROOT"/conf/conf.sh"
fi
