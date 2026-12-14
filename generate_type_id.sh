#!/bin/sh
# generate_type_id.sh — Generate type ID headers from templates using cryptographic hashes
#
# Usage: ./generate_type_id.sh <template_file> <output_file> <type_name>
#
# This script reads a template file, computes the SHA-256 hash of the type name,
# splits it into two 64-bit values to avoid compiler warnings with 128-bit hex literals,
# and substitutes @TYPE_NAME@ and @HASH_UPPER@/@HASH_LOWER@ placeholders in the template.

set -e

if [ $# -ne 3 ]
then
  echo "Usage: $0 <template_file> <output_file> <type_name>" >&2
  exit 1
fi

TEMPLATE_FILE="$1"
OUTPUT_FILE="$2"
TYPE_NAME="$3"

# Create output directory if needed
mkdir -p "$(dirname "$OUTPUT_FILE")"

# Compute SHA-256 hash of the type name and extract first 32 hex chars (128 bits)
FULL_HASH="$(echo -n "$TYPE_NAME" | sha256sum | cut -c1-32)"

# Split into upper (first 16 chars) and lower (last 16 chars) 64-bit values using POSIX-compatible syntax
HASH_UPPER="$(expr substr "$FULL_HASH" 1 16)"
HASH_LOWER="$(expr substr "$FULL_HASH" 17 16)"

# Substitute placeholders in template and write to output file
sed -e "s/@TYPE_NAME@/$TYPE_NAME/g" \
    -e "s/@HASH_UPPER@/$HASH_UPPER/g" \
    -e "s/@HASH_LOWER@/$HASH_LOWER/g" \
    "$TEMPLATE_FILE" > "$OUTPUT_FILE"

echo "✓ Generated $OUTPUT_FILE (type_id for '$TYPE_NAME'): 0x$HASH_UPPER:$HASH_LOWER" >&2
