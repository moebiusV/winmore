#! /bin/sh
# mkpages.sh -- make docs/index.md (the GitHub Pages site) from README.md: the same page, with the image
# paths relative to docs/, the links to files outside docs/ pointing at GitHub, and the theme's front matter.
# Run it after changing README.md.
set -e
top=$(cd "$(dirname "$0")/.." && pwd)
gh=https://github.com/moebiusV/winmore/blob/main
{
    printf -- '---\ntitle: winmore\ndescription: less is more.  but also, more is more.  A window for reading, marking up and arguing about text, with the keys of more and the modes of vi\n---\n\n'
    sed -e 's|docs/img/|img/|g' \
        -e 's|(docs/ssh.md)|(ssh.html)|g' \
        -e "s|(COPYING)|($gh/COPYING)|g" \
        -e "s|(INSTALL)|($gh/INSTALL)|g" \
        -e "s|(MODES.md)|($gh/MODES.md)|g" \
        -e "s|(winmore.1)|($gh/winmore.1)|g" \
        -e "s|(examples/\([^)]*\))|($gh/examples/\1)|g" \
        "$top/README.md"
} > "$top/docs/index.md"
echo "wrote docs/index.md"
