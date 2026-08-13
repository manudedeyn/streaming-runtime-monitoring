#!/usr/bin/env bash
# Provision a real Azure Event Hub for the end-to-end monitoring test, then
# run the harness against it. Tear down with azure_teardown.sh when done.
#
#   ./azure_provision.sh <subscription-id>
#
# Creates (Event Hubs Basic tier, cheapest): a resource group, a namespace,
# and the `stream-events` hub. Prints nothing secret to disk; the connection
# string is exported into the environment only for the run.
set -euo pipefail

SUB="${1:?usage: azure_provision.sh <subscription-id>}"
RG="${RG:-rg-bison-monitor-test}"
LOC="${LOC:-westeurope}"
NS="${NS:-ehns-bison-$RANDOM$RANDOM}"
HUB="${HUB:-stream-events}"

echo "subscription : $SUB"
echo "resource grp : $RG ($LOC)"
echo "namespace    : $NS   hub: $HUB"

az account set --subscription "$SUB"
az provider register --namespace Microsoft.EventHub --subscription "$SUB" >/dev/null
az group create -n "$RG" -l "$LOC" --subscription "$SUB" -o none
az eventhubs namespace create -n "$NS" -g "$RG" -l "$LOC" --sku Basic --subscription "$SUB" -o none
az eventhubs eventhub create -n "$HUB" --namespace-name "$NS" -g "$RG" \
    --partition-count 4 --cleanup-policy Delete --retention-time-in-hours 24 \
    --subscription "$SUB" -o none

CONN=$(az eventhubs namespace authorization-rule keys list \
    --namespace-name "$NS" -g "$RG" --name RootManageSharedAccessKey \
    --subscription "$SUB" --query primaryConnectionString -o tsv)

echo "namespace is Active. Running harness against the cloud Event Hub..."
export EH_CONNECTION="$CONN"
export EH_NAME="$HUB"
export DYLD_LIBRARY_PATH="$PWD/bin/Release/net10.0:$PWD:${DYLD_LIBRARY_PATH:-}"
dotnet run -c Release

echo
echo "Remember to tear down to stop billing:  ./azure_teardown.sh $SUB"
echo "(namespace used: $NS — pass NS=$NS to teardown, or just delete the RG)"
