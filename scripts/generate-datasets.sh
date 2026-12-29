#!/usr/bin/env bash
set -euo pipefail

BIN="./nd-ch-fjsp"
OUT_ROOT="datasets"

# Seeds
COMMON_SEED=1464451241
TRAIN_SEED=1270888867
TEST_SEED=1112445420

TRAIN_SIZE=200000
TEST_SIZE=10

T_MIN=10
T_MAX=100

# Default SETUP ETA
SETUP_ETA_EXP1=1
SETUP_ETA_EXP2=1

# Variants
VARIANTS=(random machine asymmetric clustered resource)

# --- EXPERIMENT 1: Synthetic factories with sizes of MK2, MK4, MK15 ---
# Format: "name machines op_types jobs_min jobs_max len_min len_max alt_min alt_max"
EXP1_CONFIGS=(
  "MK2  6  15  8 12  5  6  1 6"
  "MK4  8  15 12 18  3  9  1 3"
  "MK15 15 30 24 36  8 11  1 5"
)

for cfg in "${EXP1_CONFIGS[@]}"; do
  read -r name m t jmin jmax lmin lmax amin amax <<< "$cfg"
  for variant in "${VARIANTS[@]}"; do
    base_dir="${OUT_ROOT}/exp1/${name}_${variant}"
    echo "[Exp1] ${name} | ${variant} | train (${TRAIN_SIZE}) & test (${TEST_SIZE})"

    "$BIN" --generate \
      --output_dir="${base_dir}/train" \
      --machines="$m" --operation_types="$t" \
      --jobs_min="$jmin" --jobs_max="$jmax" \
      --job_len_min="$lmin" --job_len_max="$lmax" \
      --num_alt_min="$amin" --num_alt_max="$amax" \
      --t_min=$T_MIN --t_max=$T_MAX \
      --set_size="$TRAIN_SIZE" \
      --common_seed="$COMMON_SEED" \
      --setup_variant="$variant" \
      --setup_eta="$SETUP_ETA_EXP1" \
      --seed="$TRAIN_SEED"

    "$BIN" --generate \
      --output_dir="${base_dir}/test" \
      --machines="$m" --operation_types="$t" \
      --jobs_min="$jmin" --jobs_max="$jmax" \
      --job_len_min="$lmin" --job_len_max="$lmax" \
      --num_alt_min="$amin" --num_alt_max="$amax" \
      --t_min=$T_MIN --t_max=$T_MAX \
      --set_size="$TEST_SIZE" \
      --common_seed="$COMMON_SEED" \
      --setup_variant="$variant" \
      --setup_eta="$SETUP_ETA_EXP1" \
      --seed="$TEST_SEED"
  done
done

# --- EXPERIMENT 2: Factories directly from BrandimarteMk1-15.fjs, random variant ---
for id in $(seq 1 15); do
  train_dir="${OUT_ROOT}/exp2/MK${id}_random/train"
  echo "[Exp2] MK${id} | random | train (${TRAIN_SIZE})"

  "$BIN" --generate \
    --brandimarte="$id" \
    --output_dir="$train_dir" \
    --set_size="$TRAIN_SIZE" \
    --common_seed="$COMMON_SEED" \
    --setup_variant=random \
    --setup_eta="$SETUP_ETA_EXP2" \
    --seed="$TRAIN_SEED"
done
