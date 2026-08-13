#!/usr/bin/env bash
# Delete the resource group created by azure_provision.sh (stops all billing).
#
#   ./azure_teardown.sh <subscription-id>
set -euo pipefail
SUB="${1:?usage: azure_teardown.sh <subscription-id>}"
RG="${RG:-rg-bison-monitor-test}"
echo "deleting resource group $RG in subscription $SUB ..."
az group delete -n "$RG" --subscription "$SUB" --yes --no-wait
echo "delete requested (running in background); verify with: az group show -n $RG --subscription $SUB"
