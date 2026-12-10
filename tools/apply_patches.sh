#!/bin/sh
# vf4-nx: applies patches/*.patch to upstream/, each once. Upstream is pinned
# to the commit in UPSTREAM_COMMIT; a newer one may need the patches redone.
# upstream/.vf4nx-patched lists the patches applied (an empty one, from
# before the list: 0001 only), so a new patch goes on over the old ones.
set -e
cd "$(dirname "$0")/.."
[ -d upstream/.git ] || { echo "upstream/ is not a clone: README.md, step 2"; exit 1; }
mark=upstream/.vf4nx-patched
if [ -f "$mark" ] && [ ! -s "$mark" ]; then
    echo "0001-switch-host.patch" > "$mark"
fi
touch "$mark"
for p in patches/*.patch; do
    name=$(basename "$p")
    if grep -qx "$name" "$mark"; then
        continue
    fi
    echo "applying $p"
    git -C upstream apply --whitespace=nowarn "../$p"
    echo "$name" >> "$mark"
done
echo "ok"
