#include "diagnostics.hpp"
#include "cue_sheet.hpp"
#include "media.hpp"
#include "offline_setup.hpp"
#include "workspace.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <libunshield.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <locale.h>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace boarder {
namespace {
using Size = std::uintmax_t;
using namespace std::string_view_literals;
constexpr Size storage_limit = 8ULL << 30;
constexpr auto ownership_file = ".boarderzone-import";
constexpr auto ownership = "boarderzone-native installation 1\n"sv;
constexpr auto edition_file = "boarderzone-edition.txt";

[[noreturn]] void fail(const std::string& reason) { throw std::runtime_error(reason); }

// Archive paths are metadata, never output paths until validated. Treat DOS
// separators as separators even when the archive claims to be Unix-made.
fs::path relative_name(std::string name) {
    std::ranges::replace(name, '\\', '/');
    if (name.empty() || name.size() > 2048 || name.front() == '/' || name.contains(':') ||
        name.contains('\0'))
        fail("Unsafe media path: " + name);
    fs::path result;
    unsigned depth = 0;
    for (const auto& part : fs::path(name)) {
        if (part.empty() || part == ".") continue;
        if (part == ".." || part.native().size() > 255 || ++depth > 64)
            fail("Unsafe media path: " + name);
        result /= part;
    }
    return result;
}

bool has_leaf(std::string_view key, std::string_view leaf) {
    return key.ends_with(leaf) && (key.size() == leaf.size() || key[key.size() - leaf.size() - 1] == '/');
}

bool resource(std::string_view key) {
    constexpr std::string_view folders[] = {"data/", "saved_data/", "supreme/", "editor_data/",
        "menu_editor_data/", "images/", "testdata/", "mods/"};
    constexpr std::string_view extensions[] = {".txt", ".hx", ".jpg", ".jpeg", ".au", ".dat", ".skl",
        ".bin", ".bin1", ".bin2", ".bin3", ".skn", ".lst", ".vue", ".wav", ".opt", ".phy", ".max",
        ".mat", ".hms", ".cnf", ".chs", ".adp", ".avi", ".sav", ".rpl", ".ini", ".cfg"};
    return std::ranges::any_of(folders, [&](auto folder) { return key.starts_with(folder); }) &&
           (has_targa_extension(key) || std::ranges::any_of(extensions, [&](auto ext) { return key.ends_with(ext); }));
}

// These game-owned subtrees can contain copies of roster and course files.
bool user_content(std::string_view prefix) {
    while (!prefix.empty()) {
        const auto slash = prefix.find('/');
        const auto component = prefix.substr(0, slash);
        if (component == "mods" || component == "saved_data") return true;
        if (slash == prefix.npos) break;
        prefix.remove_prefix(slash + 1);
    }
    return false;
}

bool package(std::string_view key) {
    return key.ends_with(".iso") || key.ends_with(".cue") || key.ends_with(".zip") || key.ends_with(".7z");
}

bool disc_media(std::string_view key) {
    return (key.starts_with("data/music/") && key.ends_with(".adp")) ||
           (key.starts_with("data/anims/") && key.ends_with(".hms")) || key == "data/intro/intro.avi";
}

bool interesting(std::string_view key) {
    if (key.starts_with("crack/") || key.contains("/crack/")) return false;
    if (has_leaf(key, "setup.exe") || has_leaf(key, "boarderz.exe") || has_leaf(key, "supreme.exe") ||
        has_leaf(key, edition_file) || package(key) || key.ends_with(".cab") || key.ends_with(".hdr") ||
        key.ends_with(".bin"))
        return true;
    for (;;) {
        if (resource(key)) return true;
        auto separator = key.find('/');
        if (separator == key.npos) return false;
        key.remove_prefix(separator + 1);
    }
}

// A file can be a slice of a disc or of the MFS3 embedded inside that disc.
// Keep the original name for presentation but index it like a Windows path.
struct File {
    fs::path name, source;
    Size size, offset = 0;
    bool scratch = false;
};
using Tree = std::map<std::string, File>;

void add(Tree& tree, File file) {
    auto key = resource_key(file.name.native());
    if (interesting(key) && !tree.emplace(key, std::move(file)).second)
        fail("Conflicting case-insensitive media paths: " + key);
}

class Input {
    const File& file;
    int descriptor;
public:
    explicit Input(const File& source) : file(source),
        descriptor(open(file.source.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC)) {
        struct stat info{};
        if (descriptor < 0 || fstat(descriptor, &info) || !S_ISREG(info.st_mode) ||
            file.offset + file.size > static_cast<Size>(info.st_size)) {
            if (descriptor >= 0) close(descriptor);
            fail("Cannot read regular file: " + file.source.string());
        }
    }
    ~Input() { close(descriptor); }
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;
    int fd() const { return descriptor; }
    void read(Size start, char* output, std::size_t length) const {
        if (start > file.size || length > file.size - start) fail("Invalid extent in " + file.name.string());
        while (length) {
            auto count = pread(descriptor, output, length, static_cast<off_t>(file.offset + start));
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) fail("Short read from " + file.source.string());
            output += count;
            start += count;
            length -= count;
        }
    }
};

std::string small_text(const File& file) {
    if (file.size > 128) return {};
    std::string result(file.size, '\0');
    Input(file).read(0, result.data(), result.size());
    return result;
}

std::uint32_t little(const char* data, int width = 4) {
    std::uint32_t value = 0;
    while (width) value = (value << 8) | static_cast<unsigned char>(data[--width]);
    return value;
}

std::uint32_t mirrored(const char* data, int width = 4) {
    for (int i = 0; i < width; ++i)
        if (data[i] != data[2 * width - i - 1]) fail("Inconsistent ISO directory or volume fields");
    return little(data, width);
}

std::string iso_name(std::string_view name, bool joliet) {
    if (!joliet) return std::string(name.substr(0, name.find(';')));
    if (name.size() % 2) fail("Invalid Joliet filename");
    std::string result;
    for (std::size_t i = 0; i < name.size(); i += 2) {
        auto code = static_cast<unsigned char>(name[i]) * 256 + static_cast<unsigned char>(name[i+1]);
        if (code >= 0xd800 && code <= 0xdfff) fail("Invalid Joliet character");
        if (code < 128) result += static_cast<char>(code);
        else {
            if (code >= 2048) {
                result += static_cast<char>(0xe0 | (code >> 12));
                result += static_cast<char>(0x80 | ((code >> 6) & 63));
            } else result += static_cast<char>(0xc0 | (code >> 6));
            result += static_cast<char>(0x80 | (code & 63));
        }
    }
    return result;
}

// libarchive translates filenames through the calling thread's locale.
// A CLI started in the C locale must read the same paths as the Qt worker.
class ArchiveLocale {
    locale_t utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
    locale_t previous = utf8 ? uselocale(utf8) : nullptr;
public:
    ArchiveLocale() {
        if (!previous) {
            if (utf8) freelocale(utf8);
            fail("Cannot enable UTF-8 archive filenames");
        }
    }
    ~ArchiveLocale() {
        uselocale(previous);
        freelocale(utf8);
    }
};

bool within(const fs::path& path, const fs::path& parent);

// Do not publish a snapshot of source files or live saves that changed while
// the copied tree was being verified. Directory stamps also catch new entries.
class FileChanges {
    const char* reason;
    std::map<fs::path, struct stat> observed;

    static bool same_time(const timespec& a, const timespec& b) {
        return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
    }

public:
    explicit FileChanges(const char* error) : reason(error) {}

    void remember(const fs::path& path) {
        auto [entry, inserted] = observed.try_emplace(path);
        if (inserted && lstat(path.c_str(), &entry->second)) fail(reason);
    }

    void check() const {
        for (const auto& [path, previous] : observed) {
            struct stat now{};
            if (lstat(path.c_str(), &now) || now.st_dev != previous.st_dev || now.st_ino != previous.st_ino ||
                now.st_mode != previous.st_mode || now.st_size != previous.st_size ||
                !same_time(now.st_mtim, previous.st_mtim) || !same_time(now.st_ctim, previous.st_ctim))
                fail(reason);
        }
    }
};

class Import {
    const Progress& progress;
    const std::string_view disc_language;
    bool selected_language = false;
    fs::path scratch;
    std::optional<FileChanges> source_changes;
    Size bytes = 0, last_report = 0;
    unsigned examined = 0, serial = 0;
    std::array<char, 128 * 1024> buffer;

    void report(std::string_view message) {
        if (progress && !progress(message, bytes)) fail("Import cancelled");
        last_report = bytes;
    }
    void inspect() {
        if (++examined > 300000) fail("Too many files; select the specific game folder instead");
        if (examined % 512 == 0) report("Inspecting media");
    }
    void reserve(Size size) const {
        if (size > storage_limit - bytes) fail("Import exceeds the 8 GiB extraction limit");
    }
    void account(Size size) {
        bytes += size;
        if (bytes - last_report >= (1 << 20)) report("Copying game files");
    }
    fs::path temporary() { return scratch / std::to_string(++serial); }

    void copy(const File& file, const fs::path& target) {
        if (file.scratch) {
            fs::rename(file.source, target);
            return;
        }
        reserve(file.size);
        Input input(file);
        std::ofstream output(target, std::ios::binary | std::ios::noreplace);
        for (Size pos = 0; pos < file.size;) {
            auto count = std::min<Size>(file.size - pos, buffer.size());
            input.read(pos, buffer.data(), count);
            if (!output.write(buffer.data(), count)) fail("Cannot write " + target.string() + "; check free space");
            pos += count;
            account(count);
        }
        output.close();
        if (!output) fail("Cannot finish writing " + target.string());
    }

    bool unchanged(const Tree& selected, const Tree& prior, const std::string& edition) {
        auto marker = prior.find(edition_file);
        if (marker == prior.end() || small_text(marker->second) != edition + "\n" ||
            prior.size() != selected.size() + 1) return false;
        report("Checking for an identical installation");
        std::array<char, 128 * 1024> previous;
        for (const auto& [key, file] : selected) {
            auto existing = prior.find(key);
            if (existing == prior.end() || existing->second.size != file.size) return false;
            if (file.source == existing->second.source) continue;
            Input left(file), right(existing->second);
            for (Size pos = 0; pos < file.size;) {
                inspect();
                Size count = std::min<Size>(file.size - pos, buffer.size());
                left.read(pos, buffer.data(), count);
                right.read(pos, previous.data(), count);
                if (!std::equal(buffer.data(), buffer.data() + count, previous.data())) return false;
                pos += count;
            }
        }
        return true;
    }

    Tree directory(const fs::path& root, bool installer_siblings = false, FileChanges* changes = nullptr) {
        if (!changes && source_changes && !within(root, scratch)) changes = &*source_changes;
        if (changes) changes->remember(root);
        Tree files;
        for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
            inspect();
            const auto& entry = *it;
            auto status = entry.symlink_status();
            auto name = entry.path().lexically_relative(root);
            if (it.depth() > 64) fail("Game folder is nested too deeply");
            if (installer_siblings && !it.depth()) {
                if (name.native().contains(':')) { it.disable_recursion_pending(); continue; }
                auto key = resource_key(name.native());
                if (key != "data" && !key.ends_with(".cab") && !key.ends_with(".hdr")) {
                    it.disable_recursion_pending();
                    continue;
                }
            }
            if (fs::is_directory(status)) {
                if (name.native().contains(':') || resource_key(name.filename().native()) == "crack")
                    it.disable_recursion_pending();
                else if (changes) changes->remember(entry.path());
                continue;
            }
            if (!fs::is_regular_file(status)) {
                // Wine's dosdevices and user directories contain links. Never
                // follow them; links cannot supply required game resources.
                continue;
            }
            if (name.native().contains(':')) continue;
            const auto count = files.size();
            add(files, {relative_name(name.native()), entry.path(), entry.file_size()});
            if (changes && files.size() != count) changes->remember(entry.path());
        }
        return files;
    }

    fs::path prefix_child(const fs::path& root, std::string_view name) {
        fs::path found;
        for (const auto& entry : fs::directory_iterator(root)) {
            inspect();
            const auto leaf = entry.path().filename();
            if (!std::ranges::equal(leaf.native(), name, [](char actual, char expected) {
                return (actual >= 'A' && actual <= 'Z' ? actual + ('a' - 'A') : actual) == expected;
            }) || !fs::is_directory(entry.symlink_status())) continue;
            if (!found.empty()) fail("Conflicting case-insensitive prefix directories: " + std::string(name));
            found = entry.path();
        }
        return found;
    }

    Tree installed_directory(const fs::path& source) {
        const auto drive = prefix_child(source, "drive_c");
        const auto pfx = prefix_child(source, "pfx");
        const auto proton_drive = pfx.empty() ? fs::path{} : prefix_child(pfx, "drive_c");
        if (!drive.empty() && proton_drive.empty()) return directory(drive);
        if (!proton_drive.empty() && drive.empty()) return directory(proton_drive);
        return directory(source);
    }

    Tree archive_files(const File& file) {
        report("Reading archive");
        ArchiveLocale locale;
        Input input(file);
        std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
        auto* handle = reader.get();
        if (!handle) fail("Cannot allocate archive reader");
        auto check = [&](int result) {
            if (result != ARCHIVE_OK) {
                const char* error = archive_error_string(handle);
                fail("Cannot read " + file.name.string() + ": " + (error ? error : "damaged archive"));
            }
        };
        check(archive_read_support_format_zip(handle));
        check(archive_read_support_format_7zip(handle));
        check(archive_read_support_format_cab(handle));
        // UTF-8 flags and Unicode path records take precedence over the
        // original DOS ZIP fallback.
        check(archive_read_set_format_option(handle, "zip", "hdrcharset", "CP437"));
        check(archive_read_open_fd(handle, input.fd(), buffer.size()));
        Tree files;
        archive_entry* entry;
        for (;;) {
            int status = archive_read_next_header(handle, &entry);
            if (status == ARCHIVE_EOF) break;
            check(status);
            inspect();
            const char* raw = archive_entry_pathname_utf8(entry);
            if (!raw) raw = archive_entry_pathname(entry);
            if (!raw) fail("Cannot decode archive filename");
            auto name = relative_name(raw);
            if (archive_entry_filetype(entry) == AE_IFLNK || archive_entry_symlink(entry) ||
                archive_entry_hardlink(entry) || archive_entry_is_encrypted(entry))
                fail("Links and encrypted archive entries are not supported: " + name.string());
            if (archive_entry_filetype(entry) == AE_IFDIR) continue;
            if (archive_entry_filetype(entry) != AE_IFREG || name.empty()) fail("Unsafe archive file: " + name.string());
            auto key = resource_key(name.native());
            if (!interesting(key)) continue;
            if (!archive_entry_size_is_set(entry) || archive_entry_size(entry) < 0) fail("Missing archive file size");
            Size length = archive_entry_size(entry);
            reserve(length);
            File member{name, temporary(), length, 0, true};
            if (!files.emplace(key, member).second) fail("Conflicting case-insensitive archive paths: " + key);
            // Keep only the name of the edition's executable, never its bytes.
            if (key.ends_with(".exe") && !has_leaf(key, "setup.exe")) continue;
            std::ofstream output(member.source, std::ios::binary | std::ios::noreplace);
            for (;;) {
                auto count = archive_read_data(handle, buffer.data(), buffer.size());
                if (count < 0) check(ARCHIVE_FATAL);
                if (!count) break;
                if (static_cast<Size>(count) > length) fail("Archive size mismatch: " + key);
                if (!output.write(buffer.data(), count)) fail("Cannot unpack archive; check free space");
                length -= count;
                account(count);
            }
            output.close();
            if (!output || length) fail("Incomplete archive member: " + key);
        }
        check(archive_read_close(handle));
        return files;
    }

    Tree disc(const File& image) {
        report("Reading disc image");
        constexpr Size sector = 2048;
        Input input(image);
        std::array<char, sector> descriptor{}, root{};
        bool joliet = false, found = false;
        for (Size block = 16; block < 80; ++block) {
            input.read(block * sector, descriptor.data(), sector);
            auto* d = descriptor.data();
            if (std::string_view(d + 1, 5) != "CD001" || d[6] != 1) fail("Invalid ISO 9660 descriptor");
            auto type = static_cast<unsigned char>(d[0]);
            if (type == 255) break;
            bool unicode = type == 2 && d[88] == '%' && d[89] == '/' && (d[90] == '@' || d[90] == 'C' || d[90] == 'E');
            if (!unicode && type != 1) continue;
            if (mirrored(d + 128, 2) != sector || mirrored(d + 80) * sector > image.size || mirrored(d + 120, 2) != 1)
                fail("Incomplete or multi-volume ISO image");
            // The Supreme disc omits the big-endian half here only. All
            // directory extents and lengths must still agree in both orders.
            if (little(d + 124) == 1) report("ISO volume sequence has an empty big-endian copy; checking all extents");
            else if (mirrored(d + 124, 2) != 1) fail("Unsupported ISO volume number");
            if (!joliet) { root = descriptor; found = true; joliet = unicode; }
        }
        if (!found || root[156] != 34) fail("No ISO root directory");
        Tree files;
        std::set<Size> visited;
        auto visit = [&, importer = this](this auto& self, const fs::path& parent, const char* record) -> void {
            importer->inspect();
            Size start = mirrored(record + 2) * sector, length = mirrored(record + 10);
            if (start > image.size || length > image.size - start || record[1] || record[26] || record[27] ||
                (record[25] & 128) || mirrored(record + 28, 2) != 1)
                fail("Invalid or unsupported ISO extent");
            if (!(record[25] & 2)) {
                add(files, {parent, image.source, length, image.offset + start});
                return;
            }
            if (length > (16 << 20) || !visited.insert(start).second) fail("Invalid ISO directory");
            std::array<char, sector> block;
            for (Size pos = 0; pos < length; pos += sector) {
                Size used = std::min(sector, length - pos);
                input.read(start + pos, block.data(), used);
                for (Size off = 0; off < used && block[off];) {
                    auto* entry = block.data() + off;
                    auto size = static_cast<unsigned char>(entry[0]);
                    if (size < 34 || size > used - off) fail("Truncated ISO directory record");
                    auto count = static_cast<unsigned char>(entry[32]);
                    if (!count || count > size - 33) fail("Invalid ISO filename length");
                    off += size;
                    if (count == 1 && (entry[33] == 0 || entry[33] == 1)) continue;
                    auto leaf = iso_name({entry + 33, count}, joliet);
                    if (leaf.empty() || leaf == "." || leaf.find_first_of("/\\") != leaf.npos) fail("Invalid ISO filename");
                    self(relative_name((parent / leaf).native()), entry);
                }
            }
        };
        visit({}, root.data() + 156);
        return files;
    }

    Tree cue_disc(const File& sheet, const Tree& media, const fs::path& selected_bin = {}) {
        if (source_changes && !within(sheet.source, scratch)) source_changes->remember(sheet.source);
        report("Reading disc track layout");
        if (sheet.size > cue_sheet_limit) fail("CUE sheet is too large");
        std::string text(sheet.size, '\0');
        Input(sheet).read(0, text.data(), text.size());
        const auto track = parse_cue_sheet(text);
        const auto key = resource_key((sheet.name.parent_path() / track.filename).native());
        auto found = media.find(key);
        if (found == media.end()) fail("Missing CUE data track; keep this file beside the sheet: " + track.filename);
        const auto& bin = found->second;
        if (!selected_bin.empty() && bin.source != selected_bin)
            fail("Selected BIN is not the CUE data track; choose the CUE sheet");
        if (source_changes && !within(bin.source, scratch)) source_changes->remember(bin.source);
        const auto range = track.range(bin.size);
        if (track.frame_size == 2048)
            return disc({bin.name, bin.source, range.logical_size, bin.offset + range.offset});

        reserve(range.logical_size);
        report("Decoding raw CD sectors");
        Input input(bin);
        File image{bin.name, temporary(), range.logical_size};
        std::ofstream output(image.source, std::ios::binary | std::ios::noreplace);
        // Compact whole frames in place. The destination never runs ahead
        // of the unread payload, including when a frame straddles its output.
        const Size batch = buffer.size() / track.frame_size * track.frame_size;
        for (Size pos = 0; pos < range.size;) {
            const auto length = std::min<Size>(range.size - pos, batch);
            input.read(range.offset + pos, buffer.data(), length);
            std::size_t written = 0;
            for (Size start = 0; start < length; start += track.frame_size) {
                auto frame = std::span(buffer).subspan(start, track.frame_size);
                auto offset = track.payload_offset(std::as_bytes(frame));
                std::memmove(buffer.data() + written, frame.data() + offset, 2048);
                written += 2048;
            }
            if (!output.write(buffer.data(), written)) fail("Cannot decode CD; check free space");
            account(written);
            pos += length;
        }
        output.close();
        if (!output) fail("Cannot finish decoding disc image");
        return disc(image);
    }

    Tree track_files(const fs::path& source, bool selected_bin) {
        Tree siblings;
        auto sheet_name = source.filename();
        if (selected_bin) sheet_name.replace_extension(".cue");
        const auto sheet_key = resource_key(sheet_name.string());
        for (const auto& entry : fs::directory_iterator(source.parent_path())) {
            inspect();
            const auto name = entry.path().filename();
            if (name.native().contains(':') || name.native().contains('\\')) continue;
            const auto key = resource_key(name.native());
            if (key != sheet_key && !key.ends_with(".bin")) continue;
            if (!fs::is_regular_file(entry.symlink_status())) continue;
            add(siblings, {name, entry.path(), entry.file_size()});
        }
        auto sheet = siblings.find(sheet_key);
        if (sheet == siblings.end()) fail("Select the matching CUE sheet alongside the BIN data track");
        return cue_disc(sheet->second, siblings, selected_bin ? source : fs::path{});
    }

    Tree offline_setup(const fs::path& source) {
        report("Reading offline installer");
        const auto extracted = temporary();
        const Size before = bytes;
        extract_offline_setup(source, extracted, storage_limit - before, [&](std::string_view phase, Size decoded) {
            if (decoded > storage_limit - before) fail("Offline installer exceeds extraction limit");
            bytes = before + decoded;
            report(phase);
            return true;
        });
        return directory(extracted);
    }

    static bool is_housemarque_setup(const File& setup) {
        std::array<char, 4> signature;
        if (setup.size < signature.size()) return false;
        Input(setup).read(setup.size - signature.size(), signature.data(), signature.size());
        return std::string_view(signature.data(), signature.size()) == "MFS3";
    }

    Tree housemarque(const File& setup, const Tree& media, const std::string& prefix) {
        report("Reading Housemarque installer data");
        Input input(setup);
        std::array<char, 32> footer;
        if (setup.size < footer.size()) fail("Incomplete Setup.exe");
        Size end = setup.size - footer.size();
        input.read(end, footer.data(), footer.size());
        if (std::string_view(footer.data() + 28, 4) != "MFS3")
            fail("Unsupported setup program; select the installed game folder or original disc");
        constexpr Size stride = 1372;
        Size count = little(footer.data() + 16);
        if (!count || count > 100000 || count * stride > end ||
            little(footer.data() + 20) != 0u - static_cast<std::uint32_t>(count * stride))
            fail("Invalid MFS3 directory size");
        Size base = end - stride * count, previous = 0;
        std::array<char, stride> record;
        Tree files;
        for (Size index = 0; index < count; ++index) {
            inspect();
            input.read(base + index * stride, record.data(), stride);
            std::string_view name(record.data(), 1288);
            auto nul = name.find('\0');
            if (nul == name.npos) fail("Unterminated MFS3 path");
            auto path = relative_name(std::string(name.substr(0, nul)));
            if (!path.native().starts_with("Sub3/")) fail("Unexpected MFS3 resource root");
            Size distance = 0u - little(record.data() + 1300), size = little(record.data() + 1304);
            if (distance > base || size > distance || (index && base - distance != previous))
                fail("Out-of-range or overlapping MFS3 resource");
            previous = base - distance + size;
            add(files, {path.lexically_relative("Sub3"), setup.source, size, setup.offset + base - distance});
        }
        if (previous != base) fail("Incomplete MFS3 payload");
        const auto choice = disc_language.empty() ? "english" : resource_key(disc_language);
        if (choice != "english" && choice != "finnish" && choice != "french" && choice != "german")
            fail("Choose English, Finnish, French or German for the disc language");
        auto language = media.find(prefix + "data/" + choice + "/language.txt");
        if (language == media.end())
            fail("Missing data/" + choice + "/language.txt; keep the disc data folder beside Setup.exe");
        auto selection = language->second;
        auto text = small_text(selection);
        while (!text.empty() && (text.back() == '\r' || text.back() == '\n')) text.pop_back();
        if (text.empty() || resource_key(text) != choice) fail("Invalid disc language file: " + choice);
        selected_language = true;
        selection.name = "Saved_Data/language.txt";
        add(files, std::move(selection));
        for (const auto& [key, file] : media) {
            if (!key.starts_with(prefix)) continue;
            auto relative = std::string_view(key).substr(prefix.size());
            if (disc_media(relative)) {
                auto loose = file;
                loose.name = file.name.native().substr(prefix.size());
                add(files, std::move(loose));
            }
        }
        return files;
    }

    Tree cabinet(const File& first, const Tree& media, const std::string& prefix) {
        if (small_signature(first) == "MSCF") {
            if (!first.offset) return archive_files(first);
            auto path = temporary();
            copy(first, path);
            return archive_files({first.name, path, first.size});
        }
        report("Reading InstallShield cabinets");
        // Give libunshield access to only private, regular dataN.cab/.hdr
        // siblings. No group or member name is passed as an output pathname.
        auto folder = temporary();
        fs::create_directory(folder);
        for (const auto& [key, file] : media) {
            if (!key.starts_with(prefix)) continue;
            auto leaf = key.substr(prefix.size());
            if (leaf.starts_with("data") && (leaf.ends_with(".cab") || leaf.ends_with(".hdr")) &&
                leaf.find_first_not_of("0123456789", 4) == leaf.size() - 4)
                copy(file, folder / leaf);
        }
        std::unique_ptr<Unshield, decltype(&unshield_close)> cab(unshield_open((folder / "data1.cab").c_str()), unshield_close);
        if (!cab) fail("Cannot read InstallShield cabinet; include data1.hdr and all dataN.cab parts");
        Tree files;
        int count = unshield_file_count(cab.get());
        if (count < 1 || count > 100000) fail("Invalid InstallShield file count");
        for (int index = 0; index < count; ++index) {
            inspect();
            if (!unshield_file_is_valid(cab.get(), index)) continue;
            int dir = unshield_file_directory(cab.get(), index);
            if (dir < 0 || dir >= unshield_directory_count(cab.get())) fail("Invalid InstallShield directory");
            auto* path = unshield_directory_name(cab.get(), dir);
            auto* leaf = unshield_file_name(cab.get(), index);
            if (!path || !leaf || !*leaf) fail("Invalid InstallShield filename");
            auto name = relative_name(*path ? std::string(path) + '/' + leaf : leaf);
            if (!interesting(resource_key(name.native()))) continue;
            File file{name, temporary(), unshield_file_size(cab.get(), index), 0, true};
            reserve(file.size);
            if (!unshield_file_save(cab.get(), index, file.source.c_str()) || fs::file_size(file.source) != file.size)
                fail("Incomplete InstallShield file: " + name.string());
            account(file.size);
            add(files, std::move(file));
        }
        return files;
    }

    static std::string small_signature(const File& file) {
        std::string signature(4, '\0');
        Input(file).read(0, signature.data(), 4);
        return signature;
    }

    // A companion disc can supply media, never a second game or replacement
    // resources. Only combine sibling images, and only with one root Setup.
    Tree disc_set(const Tree& packages, const fs::path& parent) {
        Tree combined;
        unsigned count = 0;
        for (const auto& [name, file] : packages) {
            if (!package(name) || user_content(name)) continue;
            if (++count > 16 || file.name.parent_path() != parent ||
                (!name.ends_with(".iso") && !name.ends_with(".cue")))
                fail("Multiple game packages found; select one disc or package");
            auto contents = name.ends_with(".iso") ? disc(file) : cue_disc(file, packages);
            const bool installer = contents.contains("setup.exe");
            if (installer && combined.contains("setup.exe"))
                fail("Multiple installation discs found; select just one game edition");
            bool contributed = false;
            for (auto& [key, member] : contents) {
                if (!installer && !disc_media(key))
                    fail("A companion disc must contain only soundtrack or movie data; select one game disc instead");
                add(combined, std::move(member));
                contributed = true;
            }
            if (!contributed) fail("No game media on companion disc: " + name);
        }
        if (!combined.contains("setup.exe")) fail("Missing installation disc with Setup.exe");
        return combined;
    }

    // Return one coherent game tree, never a blend of unrelated installations.
    Tree select(Tree files, std::string& edition, unsigned depth = 0, bool exact_folder = false) {
        if (depth > 3) fail("Too many nested packages; select the inner game package");
        constexpr std::string_view markers[] = {"data/boards/board_types.txt", "data/characters/player_types.txt",
            "data/levels/village/tracks/easy/resource_config.txt"};
        std::map<std::string_view, std::string_view> roots;
        for (const auto& [key, file] : files) {
            for (auto marker : markers) {
                if (!has_leaf(key, marker)) continue;
                const auto prefix = std::string_view(key).substr(0, key.size() - marker.size());
                if ((exact_folder && !prefix.empty()) || user_content(prefix)) continue;
                const auto spelling = std::string_view(file.name.native()).substr(0, prefix.size());
                const auto [root, inserted] = roots.emplace(prefix, spelling);
                if (!inserted && root->second != spelling)
                    fail("Conflicting case-insensitive game folders: " + std::string(prefix));
            }
        }
        if (roots.size() > 1) {
            const auto display = [](std::string_view prefix) {
                return prefix.empty() ? std::string(".") : std::string(prefix.substr(0, prefix.size() - 1));
            };
            fail("Multiple game installations found (" + display(roots.begin()->second) + ", " +
                 display(std::next(roots.begin())->second) + "); select one game folder");
        }
        if (!roots.empty()) {
            const auto [prefix, spelling] = *roots.begin();
            bool boarder_zone = false, supreme = false;
            const File* edition_marker = nullptr;
            // Validate all wrapper spellings before moving their backing paths.
            for (const auto& [key, file] : files) {
                if (!key.starts_with(prefix)) continue;
                const auto relative = std::string_view(key).substr(prefix.size());
                if (relative == "boarderz.exe") boarder_zone = true;
                else if (relative == "supreme.exe") supreme = true;
                else if (relative == edition_file) edition_marker = &file;
                else if (!resource(relative)) continue;
                if (!file.name.native().starts_with(spelling))
                    fail("Conflicting case-insensitive game folders: " + std::string(prefix));
            }
            if (boarder_zone && supreme) edition = "Unknown";
            else if (boarder_zone) edition = "Boarder Zone";
            else if (supreme) edition = "Supreme Snowboarding";
            else if (edition_marker) {
                const auto value = small_text(*edition_marker);
                if (value == "Boarder Zone\n") edition = "Boarder Zone";
                else if (value == "Supreme Snowboarding\n") edition = "Supreme Snowboarding";
            }
            Tree selected;
            for (auto& [key, file] : files) {
                if (!key.starts_with(prefix)) continue;
                const auto relative = std::string_view(key).substr(prefix.size());
                if (!resource(relative)) continue;
                file.name = file.name.native().substr(prefix.size());
                selected.emplace(relative, std::move(file));
            }
            return selected;
        }
        if (exact_folder) fail("No game data beside the selected executable; choose the complete game folder");
        constexpr auto ambiguous = "Multiple game packages found; select one disc or package";
        auto setup = files.end(), cab = files.end(), media = files.end();
        bool multiple_media = false;
        for (auto it = files.begin(); it != files.end(); ++it) {
            const auto& key = it->first;
            if (has_leaf(key, "data1.cab") && !user_content(key)) {
                if (cab != files.end()) fail(ambiguous);
                cab = it;
            } else if (has_leaf(key, "setup.exe") && !user_content(key)) {
                if (setup != files.end()) fail(ambiguous);
                setup = it;
            } else if (package(key) && !user_content(key)) {
                if (media == files.end()) media = it;
                else multiple_media = true;
            }
        }

        if (cab != files.end()) {
            if (media != files.end()) fail(ambiguous);
            const auto prefix = cab->first.substr(0, cab->first.size() - "data1.cab"sv.size());
            // Only a sibling non-MFS3 Setup can belong to this cabinet set.
            if (setup != files.end() &&
                (std::string_view(setup->first).substr(0, setup->first.size() - "setup.exe"sv.size()) != prefix ||
                 is_housemarque_setup(setup->second)))
                fail(ambiguous);
            return select(cabinet(cab->second, files, prefix), edition, depth + 1);
        }
        if (setup != files.end()) {
            if (media != files.end()) fail(ambiguous);
            edition = "Supreme Snowboarding";
            return select(housemarque(setup->second, files, setup->first.substr(0, setup->first.size() - "setup.exe"sv.size())),
                          edition, depth + 1);
        }
        if (media != files.end()) {
            const auto& [key, file] = *media;
            if (multiple_media) return select(disc_set(files, file.name.parent_path()), edition, depth + 1);
            if (key.ends_with(".cue")) return select(cue_disc(file, files), edition, depth + 1);
            if (key.ends_with(".iso")) return select(disc(file), edition, depth + 1);
            if (file.offset) fail("Unsupported nested disc package");
            return select(archive_files(file), edition, depth + 1);
        }
        fail("No Boarder Zone or Supreme Snowboarding data found; select the game folder, archive or disc");
    }

public:
    Import(const Progress& callback, fs::path media, std::string_view language)
        : progress(callback), disc_language(language), scratch(std::move(media)) {}

    Tree scan(const fs::path& source, std::string& edition) {
        report("Looking for game data");
        fs::create_directory(scratch);
        Tree files;
        edition = "Unknown";
        bool exact_folder = false;
        if (fs::is_directory(source)) files = installed_directory(source);
        else {
            auto key = resource_key(source.filename().native());
            File file{source.filename(), source, fs::file_size(source)};
            if (key == "boarderz.exe" || key == "supreme.exe") {
                exact_folder = true;
                files = directory(source.parent_path());
            }
            else if (key == "setup.exe" || key == "data1.cab") {
                files = directory(source.parent_path(), true);
                if (key == "setup.exe" && is_housemarque_setup(file)) {
                    edition = "Supreme Snowboarding";
                    files = housemarque(file, files, "");
                } else if (key == "setup.exe" && !files.contains("data1.cab")) files = offline_setup(source);
                else files = cabinet(files.at("data1.cab"), files, "");
            } else if (key.ends_with(".exe")) files = offline_setup(source);
            else if (key.ends_with(".cue") || key.ends_with(".bin")) files = track_files(source, key.ends_with(".bin"));
            else if (key.ends_with(".iso")) files = disc(file);
            else files = archive_files(file);
        }
        auto selected = select(std::move(files), edition, 0, exact_folder);
        if (!disc_language.empty() && !selected_language)
            fail("Disc language requires the original multilingual disc; choose Automatic for this source");
        return selected;
    }

    bool stage(const fs::path& source, const fs::path& game, const fs::path& prior, const auto& check_prior) {
        source_changes.emplace("Source changed during import");
        source_changes->remember(source);
        std::string edition;
        auto selected = scan(source, edition);
        for (const auto& [key, file] : selected)
            if (!within(file.source, scratch)) source_changes->remember(file.source);

        FileChanges prior_changes("Installation changed during import");
        const auto check_changes = [&] {
            source_changes->check();
            prior_changes.check();
            check_prior();
        };
        if (!prior.empty()) {
            report("Preserving saved games");
            check_prior();
            auto installed = directory(prior, false, &prior_changes);
            for (const auto& [key, file] : installed) {
                if (!disc_language.empty() && key == "saved_data/language.txt") continue;
                if ((key.starts_with("saved_data/") || key.starts_with("mods/")) && resource(key))
                    selected.insert_or_assign(key, file);
            }
            if (unchanged(selected, installed, edition)) {
                check_prior();
                verify_installation(Installation(prior));
                report("Already installed");
                check_changes();
                return false;
            }
        }
        fs::create_directory(game);
        std::map<std::string_view, fs::path> folders;
        const auto folder = [&](this const auto& resolve, std::string_view key,
                                std::string_view spelling) -> const fs::path& {
            auto [it, inserted] = folders.try_emplace(key);
            if (inserted) {
                const auto slash = key.rfind('/');
                if (slash == key.npos) it->second = spelling;
                else it->second = resolve(key.substr(0, slash), spelling.substr(0, slash)) /
                                  spelling.substr(slash + 1);
                fs::create_directory(game / it->second);
            }
            return it->second;
        };
        for (const auto& [key, file] : selected) {
            inspect();
            const auto slash = key.rfind('/');
            const auto spelling = std::string_view(file.name.native());
            const auto& parent = folder(std::string_view(key).substr(0, slash), spelling.substr(0, slash));
            copy(file, game / parent / file.name.filename());
        }
        for (const auto& [name, text] : {std::pair{edition_file, edition + "\n"}, std::pair{ownership_file, std::string(ownership)}}) {
            std::ofstream output(game / name, std::ios::noreplace);
            output << text;
            output.close();
            if (!output) fail("Cannot write import information");
        }
        fs::remove_all(scratch);
        report("Verifying game data");
        verify_installation(Installation(game));
        report("Ready to install");
        check_changes();
        return true;
    }
};

fs::path absolute_path(const fs::path& path) {
    if (path.empty() || path.native().contains('\0')) fail("Choose a valid installation path");
    auto result = fs::absolute(path).lexically_normal();
    if (result.filename().empty()) result = result.parent_path();
    fs::path current;
    for (const auto& component : result) {
        current /= component;
        if (fs::is_symlink(fs::symlink_status(current))) fail("Refusing symbolic link: " + current.string());
    }
    return result;
}

bool within(const fs::path& path, const fs::path& parent) {
    return std::mismatch(parent.begin(), parent.end(), path.begin(), path.end()).first == parent.end();
}

bool has_ownership(const fs::path& destination) {
    const auto marker = destination / ownership_file;
    return fs::is_regular_file(fs::symlink_status(marker)) &&
        small_text({ownership_file, marker, fs::file_size(marker)}) == ownership;
}

bool managed(const fs::path& destination) {
    const auto status = fs::symlink_status(destination);
    if (!fs::exists(status)) return false;
    if (!fs::is_directory(status) || !has_ownership(destination))
        fail("Destination already exists and is not managed by Boarder Zone Native; choose a new folder");
    return true;
}
} // namespace

nlohmann::json inspect_archive(const fs::path& source, std::string_view disc_language) {
    const auto input = absolute_path(source);
    if (!fs::is_directory(input) && !fs::is_regular_file(input)) fail("Select a regular file or game folder");
    const auto temporary = absolute_path(fs::temp_directory_path());
    if (within(temporary, input)) fail("Select a specific game folder outside the temporary workspace");
    Workspace workspace(temporary / "boarderzone-inspect");
    std::string edition;
    auto files = Import({}, workspace.root / "media", disc_language).scan(input, edition);
    auto entries = nlohmann::json::array();
    entries.get_ref<nlohmann::json::array_t&>().reserve(files.size());
    Size bytes = 0;
    std::string language;
    for (const auto& [key, file] : files) {
        if (file.size > storage_limit - bytes) fail("Selected resources exceed the 8 GiB extraction limit");
        bytes += file.size;
        if (key == "saved_data/language.txt") {
            language = small_text(file);
            language.resize(std::min(language.size(), language.find_first_of("\r\n")));
        }
        entries.push_back({{"path", key}, {"bytes", file.size}});
    }
    return {{"edition", edition}, {"language", language.empty() ? "Unknown" : language}, {"files", files.size()},
            {"bytes", bytes}, {"resources", std::move(entries)}};
}

void import_game(const fs::path& source, const fs::path& destination, const Progress& progress,
                 std::string_view disc_language) {
    const auto input = absolute_path(source), target = absolute_path(destination);
    const bool input_directory = fs::is_directory(input);
    if (!input_directory && !fs::is_regular_file(input)) fail("Select a regular file or game folder");
    const auto leaf = input_directory ? std::string{} : resource_key(input.filename().native());
    const bool installed_program = leaf == "boarderz.exe" || leaf == "supreme.exe";
    const auto original = installed_program ? input.parent_path() : input;
    if (within(original, target) || within(target, original)) fail("Keep the installation separate from the source");
    const bool replace = managed(target);
    struct stat previous{};
    if (replace && lstat(target.c_str(), &previous)) fail("Cannot inspect existing installation");
    const auto check_prior = [&] {
        if (!replace) return;
        struct stat current{};
        if (lstat(target.c_str(), &current) || !S_ISDIR(current.st_mode) || previous.st_dev != current.st_dev ||
            previous.st_ino != current.st_ino || !has_ownership(target))
            fail("Installation changed during import");
    };
    fs::create_directories(target.parent_path());
    Workspace workspace(target);
    const auto game = workspace.root / "game";
    if (!Import(progress, workspace.root / "media", disc_language)
            .stage(input, game, replace ? target : fs::path{}, check_prior)) return;
    if (renameat2(AT_FDCWD, game.c_str(), AT_FDCWD, target.c_str(), replace ? RENAME_EXCHANGE : RENAME_NOREPLACE))
        throw fs::filesystem_error("Cannot atomically publish installation", target, std::error_code(errno, std::generic_category()));
    if (replace) workspace.root.clear(); // The old installation is now <destination>.previous.XXXXXX/game.
}
} // namespace boarder
