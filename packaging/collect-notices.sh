#!/usr/bin/env bash
# Called in a fresh packaging workspace. A matching installed donor identifies
# package notices for review, not the licenses of individual compiled objects.
set -euo pipefail
export LC_ALL=C
appdir=$1 runtime=$2 plugins=$3 work=$4
out=$work/notices
mkdir "$out"
cd -- "$appdir"
shopt -s nullglob

build_id() {
    readelf -nW -- "$1" | awk '/Build ID:/ && $NF ~ /^[0-9a-f]+$/ { id = $NF; count++ }
        END { if (count == 1) print id }'
}

# linuxdeploy changes RPATHs. Match the GNU build ID, not the deployed
# file hash or SONAME alone. Never infer a donor from another userland.
declare -A ids=() donors=() owners=() packages=() versions=() notices=() states=()
files=()
for file in usr/lib/*.so* usr/plugins/*/*.so; do
    [[ -f $file && ! -L $file ]] || continue
    files+=("$file")
    ids[$file]=$(build_id "$file")
    [[ -n ${ids[$file]} ]] || continue
    if [[ $file == usr/plugins/* ]]; then
        candidates=("$plugins/${file#usr/plugins/}")
    else
        candidates=("/usr/lib/${file##*/}" /usr/lib/*-linux-gnu*/"${file##*/}"
                    /usr/lib/*-linux-gnu*/pulseaudio/"${file##*/}")
    fi
    for candidate in "${candidates[@]}"; do
        [[ -f $candidate ]] || continue
        donor=$(realpath -e -- "$candidate")
        [[ $donor == /usr/lib/* && $(build_id "$donor") == "${ids[$file]}" ]] || continue
        donors[$file]=$donor
        break
    done
done

# An unpacked SDK has no installed-package database. Accept an optional
# inventory from its verified archives, never a SONAME-to-package guess.
# Recheck each donor and copyright text against the files in this root.
archive_lists() {
    local package version digest path actual list target
    local -A wanted=()
    [[ $BOARDERZONE_NOTICE_INDEX == /* && -f $BOARDERZONE_NOTICE_INDEX ]] || {
        echo 'Use an absolute path to the package notice inventory' >&2
        return 1
    }
    for path in "${donors[@]}"; do wanted[$path]=1; done
    mkdir "$work/archives"
    while IFS=$'\t' read -r package version digest path; do
        [[ $package =~ ^[[:alnum:]][[:alnum:]_.+-]*$ && $version =~ ^[[:alnum:]_.+:~-]+$ &&
           $digest =~ ^[0-9a-f]{64}$ && $path == /usr/* ]] || {
            echo 'Invalid package notice inventory entry' >&2
            return 1
        }
        [[ ${wanted[$path]:-} || $path == "/usr/share/doc/$package/copyright" ]] || continue
        [[ -f $path ]] || continue
        target=$(realpath -e -- "$path")
        if [[ $target != "$path" ]]; then
            # Only an explicitly indexed copyright may use a shared
            # documentation directory. Verify the resolved text below.
            [[ $path == "/usr/share/doc/$package/copyright" &&
               $target =~ ^/usr/share/doc/[[:alnum:]_.+-]+/copyright$ ]] || continue
        fi
        actual=$(sha256sum -- "$target")
        [[ ${actual%% *} == "$digest" ]] || {
            printf 'Package inventory mismatch: %s\n' "$path" >&2
            return 1
        }
        list=$work/archives/$package.list
        [[ ${versions[$list]:-$version} == "$version" ]] || {
            printf 'Conflicting inventory versions: %s\n' "$package" >&2
            return 1
        }
        packages[$list]=$package
        versions[$list]=$version
        printf '%s\n' "$path" >> "$list"
        if [[ $target != "$path" ]]; then printf '%s\n' "$target" >> "$list"; fi
    done < "$BOARDERZONE_NOTICE_INDEX"
}

# Read the build root's local file lists once; neither package manager is
# required. Extracted build roots often have no installed-package database.
if (( ${#donors[@]} )); then
    printf '%s\n' "${donors[@]}" > "$work/donors"
    databases=(/var/lib/pacman/local /var/lib/dpkg/info)
    if [[ -n ${BOARDERZONE_NOTICE_INDEX:-} ]]; then
        archive_lists
        databases=("$work/archives")
    fi
    for db in "${databases[@]}"; do
        [[ -r $db && -d $db ]] || continue
        find "$db" -maxdepth 2 -type f -readable \( -name files -o -name '*.list' \) -exec awk '
            FILENAME == ARGV[1] { wanted[$0] = 1; next }
            /^\/?(usr\/)?lib\// {
                path = $0
                sub(/^\/?(usr\/)?lib\//, "/usr/lib/", path)
                if (path in wanted) print path "\t" FILENAME
            }' "$work/donors" {} +
    done > "$work/owners"
    while IFS=$'\t' read -r donor list; do
        if [[ ${owners[$donor]:-} && ${owners[$donor]} != "$list" ]]; then
            owners[$donor]=ambiguous
        else
            owners[$donor]=$list
        fi
    done < "$work/owners"
fi

# Only collect text from this package's own listed license files. A symlink
# may resolve to another such file (e.g. xz's COPYING in its doc directory).
collect_text() {
    local list=$1 path=$2 target digest
    target=$(realpath -e -- "/$path" 2>/dev/null) || return 1
    [[ $target =~ ^/usr/share/(licenses|doc)/[[:alnum:]_.+-]+/[[:alnum:]_.+-]+$ &&
       -f $target && -s $target && -r $target ]] || return 1
    if [[ $target != "/$path" ]]; then
        grep -Fxq -e "$target" -e "${target#/}" -- "$list" || return 1
    fi
    # Check the entire file, including bytes after the first block.
    tr -cd '\000-\010\013\016-\037\177' < "$target" | cmp -s - /dev/null || return 1
    digest=$(sha256sum -- "$target") || return 1
    digest=${digest%% *}
    if [[ ! -f $out/$digest.txt ]]; then
        install -m644 -- "$target" "$out/$digest.txt" || exit 1
    fi
    printf '%s.txt\n' "$digest"
}

collect_package() {
    local list=$1 package version key path text missing=0
    local -a names=()
    states[$list]='missing-owner'
    if [[ $list == "$work"/archives/*.list ]]; then
        package=${packages[$list]}
        version=${versions[$list]}
    elif [[ $list == /var/lib/pacman/local/*/files ]]; then
        [[ -r ${list%/*}/desc ]] || return 0
        package=$(awk '/^%NAME%$/ { getline; print; exit }' "${list%/*}/desc")
        version=$(awk '/^%VERSION%$/ { getline; print; exit }' "${list%/*}/desc")
    else
        [[ -r /var/lib/dpkg/status ]] || return 0
        key=${list##*/}
        key=${key%.list}
        package=${key%%:*}
        version=$(awk -v key="$key" -v pkg="$package" '
            /^Package: / { match_pkg = ($2 == pkg); installed = 0; arch = version = "" }
            match_pkg && /^Status: / { installed = ($3 == "ok" && $4 == "installed") }
            match_pkg && /^Architecture: / { arch = $2 }
            match_pkg && /^Version: / && installed && (key == pkg || key == pkg ":" arch) { print $2 }
        ' /var/lib/dpkg/status)
    fi
    [[ $package =~ ^[[:alnum:]][[:alnum:]_.+-]*$ && $version =~ ^[[:alnum:]_.+:~-]+$ ]] || return 0
    packages[$list]=$package
    versions[$list]=$version
    # collect_text only reads the same list to verify a symlink target.
    # shellcheck disable=SC2094
    while IFS= read -r path; do
        path=${path#/}
        if [[ ${path,,} == "usr/share/licenses/${package,,}/"* ]]; then
            [[ $path =~ ^usr/share/licenses/[^/]+/[[:alnum:]_.+-]+$ ]] || continue
        elif [[ ${path%/*} == "usr/share/doc/$package" ]]; then
            # Some packages install their notices only as documentation,
            # including separate texts such as COPYING and COPYING.LGPL.
            [[ ${path##*/} =~ ^(copyright|(COPYING|LICEN[CS]E)(\.[[:alnum:]_+-]+)*)$ ]] || continue
        else
            continue
        fi
        if text=$(collect_text "$list" "$path"); then
            names+=("$text")
        else
            missing=1
        fi
    done < "$list"
    if (( ! ${#names[@]} )); then
        states[$list]='missing-notice'
    else
        notices[$list]=$(printf '%s\n' "${names[@]}" | sort -u | paste -sd, -)
        states[$list]=collected
        if (( missing )); then states[$list]='partial-notices'; fi
    fi
}

# Keep the same report in both artifacts. The Type 2 runtime is outside
# the shared payload; its donor tool's license is not a runtime notice.
report=$out/BUNDLED.tsv
{
    printf 'component\tbuild_id\tpackage\tversion\tstatus\tnotices\tcorresponding_source\n'
    for file in "${files[@]}"; do
        list=-
        if [[ ! ${ids[$file]} ]]; then
            status='missing-build-id'
        elif [[ ! ${donors[$file]:-} ]]; then
            status='unmatched-donor'
        else
            list=${owners[${donors[$file]}]:--}
            case $list in
                -) status='missing-owner' ;;
                ambiguous) status='ambiguous-owner' ;;
                *)
                    if [[ ! ${states[$list]:-} ]]; then collect_package "$list"; fi
                    status=${states[$list]}
                    ;;
            esac
        fi
        printf '%s\t%s\t%s\t%s\t%s\t%s\tnot-bundled\n' "$file" "${ids[$file]:--}" \
            "${packages[$list]:--}" "${versions[$list]:--}" "$status" "${notices[$list]:--}"
    done
    id=$(build_id "$runtime")
    printf 'AppImage-only-runtime\t%s\t-\t-\tunreviewed-runtime\t-\tnot-bundled\n' "${id:--}"
} > "$report"
awk -F '\t' 'NR > 1 && $1 != "AppImage-only-runtime" { total++; if ($5 == "collected") collected++ }
    END { printf "Package notices collected for %d of %d libraries and plugins.", collected, total }' "$report"
