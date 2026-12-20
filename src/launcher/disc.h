#pragma once

// The player's own disc image into original/, as tools/extract_disc.py does it: a .cue, .bin (raw 2352-byte sectors) or .iso
// (2048) is read as ISO 9660, its boot program checked against the one build the port is written for (SLUS-20377, disc VER
// 1.02), and then every file on the disc written out. Nothing is written for any other disc. The boot program goes last, so
// an import that was stopped half way leaves a folder the launcher still sees as not set up. Saves (original/mc0) are never
// touched: the disc has no such folder.

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace launcher
{
    struct DiscFile
    {
        std::string name; // "DATA/BIN/GOODS.BIN"
        uint32_t lba = 0, size = 0;
    };

    // An ISO 9660 image. Its functions throw std::runtime_error with a sentence for the player.
    class DiscImage
    {
    public:
        explicit DiscImage(const std::filesystem::path &chosen)
        {
            const std::filesystem::path path = imageOf(chosen);
            m_in.open(path, std::ios::binary);
            std::error_code error;
            m_bytes = std::filesystem::file_size(path, error);
            if (!m_in || error)
                throw std::runtime_error("The disc image cannot be opened.");
            uint8_t head[16 + 24] = {};
            readAt(16ull * kUser, head, 6);
            if (std::memcmp(head + 1, "CD001", 5) == 0 && m_bytes % kUser == 0)
                return;
            readAt(16ull * kRaw, head, sizeof(head));
            static const uint8_t kSync[12] = {0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};
            if (std::memcmp(head, kSync, sizeof(kSync)) == 0)
            {
                m_sector = kRaw;
                m_offset = head[15] == 1 ? 16 : 24; // Mode 1, or Mode 2 Form 1
                readAt(16ull * kRaw + m_offset, head, 6);
                if (std::memcmp(head + 1, "CD001", 5) == 0)
                    return;
            }
            throw std::runtime_error("This file is not a disc image (a .cue with its .bin, or an .iso).");
        }

        // Every file on the disc; `cancel` (when given) stops the walk with "Stopped.".
        std::vector<DiscFile> files(const std::atomic<bool> *cancel = nullptr)
        {
            const std::vector<uint8_t> volume = read(16, kUser);
            std::vector<DiscFile> out;
            m_cancel = cancel;
            m_folders = 0;
            m_folderBytes = 0;
            walk(word(&volume[156 + 2]), word(&volume[156 + 10]), "", 0, out);
            return out;
        }

        std::vector<uint8_t> read(uint32_t lba, uint32_t size)
        {
            const uint64_t sectors = (static_cast<uint64_t>(size) + kUser - 1) / kUser;
            // the last raw sector may lack its error correction bytes, never its data
            const uint64_t spare = m_sector == kRaw ? m_sector - (m_offset + kUser) : 0;
            if ((lba + sectors) * m_sector > m_bytes + spare)
                throw std::runtime_error("The disc image is cut short.");
            std::vector<uint8_t> out(static_cast<size_t>(sectors * kUser));
            std::vector<uint8_t> raw(static_cast<size_t>(std::min<uint64_t>(sectors, kAtOnce) * m_sector));
            for (uint64_t done = 0; done < sectors;)
            {
                const uint64_t n = std::min<uint64_t>(sectors - done, kAtOnce);
                readAt((lba + done) * m_sector, raw.data(), static_cast<size_t>(n * m_sector));
                for (uint64_t i = 0; i < n; ++i)
                    std::memcpy(&out[static_cast<size_t>((done + i) * kUser)], &raw[static_cast<size_t>(i * m_sector + m_offset)], kUser);
                done += n;
            }
            out.resize(size);
            return out;
        }

    private:
        static constexpr uint32_t kUser = 2048, kRaw = 2352, kAtOnce = 512;

        static uint32_t word(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }

        // A .cue's first FILE, or the .bin of the same name when that one is not there (a renamed dump).
        static std::filesystem::path imageOf(const std::filesystem::path &chosen)
        {
            std::string ext = chosen.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext != ".cue")
                return chosen;
            std::ifstream in(chosen, std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::error_code error;
            if (const size_t at = text.find("FILE"); at != std::string::npos)
                if (const size_t open = text.find('"', at); open != std::string::npos)
                    if (const size_t close = text.find('"', open + 1); close != std::string::npos)
                    {
                        const std::filesystem::path named = chosen.parent_path() / text.substr(open + 1, close - open - 1);
                        if (std::filesystem::is_regular_file(named, error))
                            return named;
                    }
            std::filesystem::path same = chosen;
            same.replace_extension(".bin");
            if (std::filesystem::is_regular_file(same, error))
                return same;
            throw std::runtime_error("The .bin file that belongs to this .cue is not beside it.");
        }

        void readAt(uint64_t at, uint8_t *into, size_t size)
        {
            m_in.clear();
            m_in.seekg(static_cast<std::streamoff>(at));
            m_in.read(reinterpret_cast<char *>(into), static_cast<std::streamsize>(size));
            if (static_cast<size_t>(m_in.gcount()) != size)
                std::memset(into + m_in.gcount(), 0, size - static_cast<size_t>(m_in.gcount())); // the last raw sector may be short
        }

        // A damaged list may name folders inside themselves over and over: folders and their records are counted (the disc
        // has a few dozen folders of a sector or two), not only files.
        void walk(uint32_t lba, uint32_t size, const std::string &path, int depth, std::vector<DiscFile> &out)
        {
            if (m_cancel != nullptr && m_cancel->load())
                throw std::runtime_error("Stopped.");
            m_folderBytes += size;
            if (depth > 8 || size > (4u << 20) || out.size() > 20000 || ++m_folders > 4096 || m_folderBytes > (16u << 20))
                throw std::runtime_error("The disc image's file list is damaged.");
            const std::vector<uint8_t> data = read(lba, size);
            for (size_t i = 0; i < data.size();)
            {
                const size_t length = data[i];
                if (length == 0) // a record never crosses a sector's end
                {
                    i = (i / kUser + 1) * kUser;
                    continue;
                }
                if (length < 34 || i + length > data.size() || 33u + data[i + 32] > length)
                    throw std::runtime_error("The disc image's file list is damaged.");
                const uint8_t *record = &data[i];
                i += length;
                std::string name(reinterpret_cast<const char *>(record + 33), record[32]);
                if (name.size() == 1 && (name[0] == 0 || name[0] == 1)) // this folder, the one above
                    continue;
                name = name.substr(0, name.find(';'));
                // the name becomes part of a path on this computer: letters, digits and _ - . only, and not just dots
                const bool plain = !name.empty() && name.find_first_not_of('.') != std::string::npos &&
                                   std::all_of(name.begin(), name.end(), [](unsigned char c) {
                                       return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-' || c == '.';
                                   });
                // nor the saves' folders beside the disc's files in original/ (mc0, mc1, mc0-backups): no real disc has them
                std::string top = path.empty() ? name : path.substr(0, path.find('/'));
                std::transform(top.begin(), top.end(), top.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (!plain || top.rfind("mc0", 0) == 0 || top.rfind("mc1", 0) == 0)
                    throw std::runtime_error("The disc image's file list is damaged.");
                const std::string full = path.empty() ? name : path + "/" + name;
                if ((record[25] & 2) != 0)
                    walk(word(record + 2), word(record + 10), full, depth + 1, out);
                else
                    out.push_back({full, word(record + 2), word(record + 10)});
            }
        }

        std::ifstream m_in;
        uint64_t m_bytes = 0;
        uint32_t m_sector = kUser, m_offset = 0;
        const std::atomic<bool> *m_cancel = nullptr;
        uint32_t m_folders = 0;
        uint64_t m_folderBytes = 0;
    };

    // The import, on a thread of its own: start(), then progress() and finished() from the window's loop.
    class DiscImport
    {
    public:
        ~DiscImport() { stop(); }

        void start(const std::filesystem::path &image, const std::filesystem::path &original)
        {
            stop();
            m_cancel = false;
            m_done = m_total = 0;
            m_error.clear();
            m_running = true;
            m_thread = std::thread([this, image, original] {
                try
                {
                    run(image, original);
                }
                catch (const std::exception &e)
                {
                    m_error = e.what();
                }
                m_running.store(false, std::memory_order_release);
            });
        }
        void stop()
        {
            m_cancel = true;
            if (m_thread.joinable())
                m_thread.join();
        }
        void cancel() { m_cancel = true; } // it ends soon after, with nothing left half written
        bool running() const { return m_running.load(std::memory_order_acquire); }
        // True once after the import ended; `error` says why it failed, empty when the disc is in place.
        bool finished(std::string &error)
        {
            if (!m_thread.joinable() || running())
                return false;
            m_thread.join();
            error = m_error;
            return true;
        }
        float progress() const
        {
            const uint64_t total = m_total;
            return total != 0 ? static_cast<float>(static_cast<double>(m_done) / static_cast<double>(total)) : 0.0f;
        }

    private:
        static constexpr const char *kBoot = "SLUS_203.77";
        static constexpr uint32_t kBootCrc32 = 0x4FA3F727u;

        void run(const std::filesystem::path &image, const std::filesystem::path &original)
        {
            DiscImage disc(image);
            std::vector<DiscFile> files = disc.files(&m_cancel);
            const auto boot = std::find_if(files.begin(), files.end(), [](const DiscFile &f) { return f.name == kBoot; });
            if (boot == files.end())
                throw std::runtime_error("This is not the North American Metropolismania disc (SLUS-20377).");
            const std::vector<uint8_t> program = disc.read(boot->lba, boot->size);
            if (SDL_crc32(0, program.data(), program.size()) != kBootCrc32)
                throw std::runtime_error("This Metropolismania disc is another revision (needed: SLUS-20377, disc version 1.02).");
            std::iter_swap(boot, files.end() - 1); // the boot program last

            uint64_t total = 0;
            for (const DiscFile &f : files)
                total += f.size;
            m_total = total;
            std::error_code error;
            std::filesystem::create_directories(original, error);
            if (const auto space = std::filesystem::space(original, error); !error && space.available < total + (64u << 20))
                throw std::runtime_error("There is not enough free space (about 600 MB).");
            for (const DiscFile &f : files)
            {
                if (m_cancel)
                    throw std::runtime_error("Stopped.");
                const std::filesystem::path to = original / f.name;
                std::filesystem::create_directories(to.parent_path(), error);
                std::filesystem::path part = to;
                part += ".part";
                const PartFile keep{part};
                {
                    std::ofstream out(part, std::ios::binary | std::ios::trunc);
                    constexpr uint32_t kPiece = 2048u * 2048u; // whole sectors
                    const char *kWriteFailed = "A file could not be written (is the disk full, or the folder protected?).";
                    for (uint64_t at = 0; at < f.size; at += kPiece) // 64-bit: a file near 4 GB must not wrap back to 0
                    {
                        if (m_cancel)
                            throw std::runtime_error("Stopped.");
                        const uint32_t length = static_cast<uint32_t>(std::min<uint64_t>(kPiece, f.size - at));
                        const std::vector<uint8_t> piece = disc.read(f.lba + static_cast<uint32_t>(at / 2048u), length);
                        out.write(reinterpret_cast<const char *>(piece.data()), static_cast<std::streamsize>(piece.size()));
                        if (!out)
                            throw std::runtime_error(kWriteFailed);
                        m_done += piece.size();
                    }
                    out.close();
                    if (!out)
                        throw std::runtime_error(kWriteFailed);
                }
                std::filesystem::rename(part, to, error); // over an older copy
                if (error)
                    throw std::runtime_error("A file could not be put in place: " + f.name);
            }
        }

        // A file being written, gone again when the import stops in the middle of it (after the rename there is none).
        struct PartFile
        {
            std::filesystem::path path;
            ~PartFile()
            {
                std::error_code error;
                std::filesystem::remove(path, error);
            }
        };

        std::thread m_thread;
        std::atomic<bool> m_running{false}, m_cancel{false};
        std::atomic<uint64_t> m_done{0}, m_total{0};
        std::string m_error; // written by the thread before m_running goes false
    };
}
