/**
 * @file storage.hh
 * @brief Persistent storage for application data
 */
#pragma once

#include <cstddef>
#include <sdlpp/core/sdl.hh>

#include <sdlpp/detail/pointer.hh>
#include <sdlpp/io/filesystem.hh>
#include <sdlpp/core/error.hh>

#include <sdlpp/detail/expected.hh>
#include <sdlpp/detail/utf8_path.hh>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sdlpp {
    // Forward declarations
    class storage;

    // Storage glob flags
    enum class glob_flags : std::uint32_t {
        none = 0,
        case_insensitive = SDL_GLOB_CASEINSENSITIVE,
    };

    [[nodiscard]] constexpr glob_flags operator|(glob_flags lhs, glob_flags rhs) noexcept {
        return static_cast <glob_flags>(
            static_cast <std::uint32_t>(lhs) | static_cast <std::uint32_t>(rhs)
        );
    }

    [[nodiscard]] constexpr glob_flags operator&(glob_flags lhs, glob_flags rhs) noexcept {
        return static_cast <glob_flags>(
            static_cast <std::uint32_t>(lhs) & static_cast <std::uint32_t>(rhs)
        );
    }

    [[nodiscard]] constexpr bool has_flag(glob_flags flags, glob_flags flag) noexcept {
        return (flags & flag) == flag;
    }

    // Storage enumerate callback
    using enumerate_callback = std::function <SDL_EnumerationResult(const std::string& name)>;

    // Storage interface for custom implementations
    struct storage_interface {
        using close_fn = bool(*)(void* userdata);
        using ready_fn = bool(*)(void* userdata);
        using enumerate_fn = bool(*)(void* userdata, const char* path, SDL_EnumerateDirectoryCallback callback,
                                     void* callback_userdata);
        using info_fn = bool(*)(void* userdata, const char* path, SDL_PathInfo* info);
        using read_file_fn = bool(*)(void* userdata, const char* path, void* destination, std::uint64_t length);
        using write_file_fn = bool(*)(void* userdata, const char* path, const void* source, std::uint64_t length);
        using mkdir_fn = bool(*)(void* userdata, const char* path);
        using remove_fn = bool(*)(void* userdata, const char* path);
        using rename_fn = bool(*)(void* userdata, const char* oldpath, const char* newpath);
        using copy_fn = bool(*)(void* userdata, const char* oldpath, const char* newpath);
        using space_remaining_fn = std::uint64_t(*)(void* userdata);

        close_fn close = nullptr;
        ready_fn ready = nullptr;
        enumerate_fn enumerate = nullptr;
        info_fn info = nullptr;
        read_file_fn read_file = nullptr;
        write_file_fn write_file = nullptr;
        mkdir_fn mkdir = nullptr;
        remove_fn remove = nullptr;
        rename_fn rename = nullptr;
        copy_fn copy = nullptr;
        space_remaining_fn space_remaining = nullptr;

        [[nodiscard]] SDL_StorageInterface to_sdl() const noexcept {
            // SDL refuses an interface whose version is not its size (SDL_INIT_INTERFACE)
            return SDL_StorageInterface{
                .version = static_cast <Uint32>(sizeof(SDL_StorageInterface)),
                .close = close,
                .ready = ready,
                .enumerate = enumerate,
                .info = info,
                .read_file = read_file,
                .write_file = write_file,
                .mkdir = mkdir,
                .remove = remove,
                .rename = rename,
                .copy = copy,
                .space_remaining = space_remaining
            };
        }
    };

    // RAII storage container
    class storage {
        public:
            using storage_ptr = pointer <SDL_Storage, SDL_CloseStorage>;

            // Constructors
            storage() noexcept = default;

            explicit storage(storage_ptr ptr) noexcept
                : ptr_(std::move(ptr)) {
            }

            // Factory methods for different storage types

            /**
             * @brief Open title storage (read-only game content)
             * @param override Optional override path for the title storage root
             * @param props Optional properties for storage configuration
             * @return Storage instance or error
             */
            [[nodiscard]] static expected <storage, std::string> open_title(
                const std::string_view& override = {},
                SDL_PropertiesID props = 0) noexcept {
                // SDL requires null-terminated strings
                const std::string override_str(override);
                auto* raw = SDL_OpenTitleStorage(override_str.empty() ? nullptr : override_str.c_str(),
                                                 props);
                if (!raw) {
                    return make_unexpectedf(get_error());
                }
                return storage{storage_ptr{raw}};
            }

            /**
             * @brief Open user storage (read/write user data)
             * @param org Organization name
             * @param app Application name
             * @param props Optional properties for storage configuration
             * @return Storage instance or error
             */
            [[nodiscard]] static expected <storage, std::string> open_user(
                const std::string_view& org,
                const std::string_view& app,
                SDL_PropertiesID props = 0) noexcept {
                // SDL requires null-terminated strings
                const std::string org_str(org);
                const std::string app_str(app);
                auto* raw = SDL_OpenUserStorage(org_str.c_str(), app_str.c_str(), props);
                if (!raw) {
                    return make_unexpectedf(get_error());
                }
                return storage{storage_ptr{raw}};
            }

            /**
             * @brief Open file storage (general filesystem access)
             * @param path Path to the storage root
             * @return Storage instance or error
             */
            [[nodiscard]] static expected <storage, std::string> open_file(
                const std::filesystem::path& path) noexcept {
                auto* raw = SDL_OpenFileStorage(sdlpp::detail::path_to_utf8(path).c_str());
                if (!raw) {
                    return make_unexpectedf(get_error());
                }
                return storage{storage_ptr{raw}};
            }

            /**
             * @brief Open custom storage with user-defined interface
             * @param iface Storage interface implementation
             * @param userdata User data passed to interface callbacks
             * @return Storage instance or error
             */
            [[nodiscard]] static expected <storage, std::string> open_custom(
                const storage_interface& iface,
                void* userdata) noexcept {
                auto sdl_iface = iface.to_sdl();
                auto* raw = SDL_OpenStorage(&sdl_iface, userdata);
                if (!raw) {
                    return make_unexpectedf(get_error());
                }
                return storage{storage_ptr{raw}};
            }

            // Storage operations

            /**
             * @brief Check if storage is ready for use
             * @return true if ready, false otherwise
             */
            [[nodiscard]] bool is_ready() const noexcept {
                return ptr_ && SDL_StorageReady(ptr_.get());
            }

            /**
             * @brief Get remaining storage space
             * @return Remaining space in bytes, or 0 if unavailable
             */
            [[nodiscard]] std::uint64_t get_space_remaining() const noexcept {
                return ptr_ ? SDL_GetStorageSpaceRemaining(ptr_.get()) : 0;
            }

            /**
             * @brief Close the storage now (SDL_CloseStorage): SDL commits what was written, and
             *        a failure to commit is reported here, where the destructor would drop it.
             * @return An error when the storage was not open or SDL reports one; the storage is
             *         closed either way.
             */
            [[nodiscard]] expected <void, std::string> close() noexcept {
                if (!ptr_) {
                    return make_unexpectedf("Storage not initialized");
                }
                if (!SDL_CloseStorage(ptr_.release())) {
                    return make_unexpectedf(get_error());
                }
                return {};
            }

            /**
             * @brief Get the native SDL_Storage handle
             * @return Raw pointer to SDL_Storage
             */
            [[nodiscard]] SDL_Storage* native_handle() const noexcept {
                return ptr_.get();
            }

            // File operations

            /**
             * @brief Get file size
             * @param path Path to the file
             * @return File size or error
             */
            [[nodiscard]] expected <std::uint64_t, std::string> get_file_size(
                const std::string_view& path) const noexcept {
                if (!ptr_) {
                    return make_unexpectedf("Storage not initialized");
                }

                std::uint64_t size = 0;
                const std::string path_str(path);
                if (!SDL_GetStorageFileSize(ptr_.get(), path_str.c_str(), &size)) {
                    return make_unexpectedf(get_error());
                }
                return size;
            }

            /**
             * @brief Read entire file contents
             * @param path Path to the file
             * @return File contents or error
             */
            [[nodiscard]] expected <std::vector <std::uint8_t>, std::string> read_file(
                const std::string_view& path) const noexcept {
                auto size_result = get_file_size(path);
                if (!size_result) {
                    return make_unexpectedf(size_result.error());
                }

                std::vector <std::uint8_t> buffer(size_result.value());
                if (!buffer.empty()) {
                    const std::string path_str(path);
                    if (!SDL_ReadStorageFile(ptr_.get(), path_str.c_str(), buffer.data(), buffer.size())) {
                        return make_unexpectedf(get_error());
                    }
                }
                return buffer;
            }

            /**
             * @brief Read file into provided buffer
             * @param path Path to the file
             * @param buffer Destination buffer
             * @return true on success, false on error
             */
            [[nodiscard]] bool read_file_into(
                const std::string_view& path,
                std::span <std::uint8_t> buffer) const noexcept {
                return ptr_ && SDL_ReadStorageFile(ptr_.get(), std::string(path).c_str(),
                                                   buffer.data(), buffer.size());
            }

            /**
             * @brief Write data to file
             * @param path Path to the file
             * @param data Data to write
             * @return true on success, false on error
             */
            [[nodiscard]] bool write_file(
                const std::string_view& path,
                std::span <const std::uint8_t> data) const noexcept {
                return ptr_ && SDL_WriteStorageFile(ptr_.get(), std::string(path).c_str(),
                                                    data.data(), data.size());
            }

            /**
             * @brief Write string to file
             * @param path Path to the file
             * @param content String content to write
             * @return true on success, false on error
             */
            [[nodiscard]] bool write_file(
                const std::string_view& path,
                const std::string_view& content) const noexcept {
                return write_file(path, std::span{
                                      reinterpret_cast <const std::uint8_t*>(content.data()),
                                      content.size()
                                  });
            }

            // Directory operations

            /**
             * @brief Create directory
             * @param path Path to the directory
             * @return true on success, false on error
             */
            [[nodiscard]] bool create_directory(const std::string_view& path) const noexcept {
                return ptr_ && SDL_CreateStorageDirectory(ptr_.get(), std::string(path).c_str());
            }

            /**
             * @brief Enumerate directory contents
             * @param path Path to the directory
             * @param callback Callback function called for each entry
             * @return true on success, false on error
             */
            [[nodiscard]] bool enumerate_directory(
                const std::string_view& path,
                enumerate_callback callback) const noexcept {
                if (!ptr_ || !callback) {
                    return false;
                }

                struct callback_data {
                    enumerate_callback* cb;
                };

                callback_data data{&callback};

                auto enum_cb = [](void* userdata, [[maybe_unused]] const char* dirname,
                                  const char* fname) -> SDL_EnumerationResult {
                    auto* cb_data = static_cast <callback_data*>(userdata);
                    return (*cb_data->cb)(fname ? fname : "");
                };

                return SDL_EnumerateStorageDirectory(ptr_.get(), std::string(path).c_str(), enum_cb, &data);
            }

            /**
             * @brief List directory contents
             * @param path Path to the directory
             * @return List of entries or error
             */
            [[nodiscard]] expected <std::vector <std::string>, std::string> list_directory(
                const std::string_view& path) const noexcept {
                if (!ptr_) {
                    return make_unexpectedf("Storage not initialized");
                }
                std::vector <std::string> entries;

                bool success = enumerate_directory(path, [&entries](const std::string& name) {
                    entries.push_back(name);
                    return SDL_ENUM_CONTINUE;
                });

                if (!success) {
                    return make_unexpectedf(get_error());
                }
                return entries;
            }

            /**
             * @brief Glob directory contents with pattern matching
             * @param path Path to the directory
             * @param pattern Glob pattern (e.g., "*.txt"); empty matches every entry
             * @param flags Glob flags
             * @return List of matching entries or error
             */
            [[nodiscard]] expected <std::vector <std::string>, std::string> glob_directory(
                const std::string_view& path,
                const std::string_view& pattern,
                glob_flags flags = glob_flags::none) const noexcept {
                if (!ptr_) {
                    return make_unexpectedf("Storage not initialized");
                }

                // SDL requires null-terminated strings; a null pattern matches everything
                const std::string path_str(path);
                const std::string pattern_str(pattern);
                int count = 0;
                auto** paths = SDL_GlobStorageDirectory(ptr_.get(), path_str.c_str(),
                                                        pattern_str.empty() ? nullptr : pattern_str.c_str(),
                                                        static_cast <SDL_GlobFlags>(flags), &count);

                // SDL returns NULL on failure, and an allocated (possibly empty) array on success
                if (!paths) {
                    return make_unexpectedf(get_error());
                }

                std::vector <std::string> glob_results;
                glob_results.reserve(static_cast <std::size_t>(count));
                // SDL returns a single allocation, iterate through the array
                for (int i = 0; i < count; ++i) {
                    if (paths[i]) {
                        glob_results.emplace_back(paths[i]);
                    }
                }
                SDL_free(paths);
                return glob_results;
            }

            // Path operations

            /**
             * @brief Get path information
             * @param path Path to query
             * @return Path information or error
             */
            [[nodiscard]] expected <path_info, std::string> get_path_info(
                const std::string_view& path) const noexcept {
                if (!ptr_) {
                    return make_unexpectedf("Storage not initialized");
                }

                SDL_PathInfo info{};
                const std::string path_str(path);
                if (!SDL_GetStoragePathInfo(ptr_.get(), path_str.c_str(), &info)) {
                    return make_unexpectedf(get_error());
                }
                return path_info::from_sdl(info);
            }

            /**
             * @brief Remove file or directory
             * @param path Path to remove
             * @return true on success, false on error
             */
            [[nodiscard]] bool remove_path(const std::string_view& path) const noexcept {
                return ptr_ && SDL_RemoveStoragePath(ptr_.get(), std::string(path).c_str());
            }

            /**
             * @brief Rename file or directory
             * @param old_path Current path
             * @param new_path New path
             * @return true on success, false on error
             */
            [[nodiscard]] bool rename_path(
                const std::string_view& old_path,
                const std::string_view& new_path) const noexcept {
                return ptr_ && SDL_RenameStoragePath(ptr_.get(), std::string(old_path).c_str(),
                                                     std::string(new_path).c_str());
            }

            /**
             * @brief Copy file
             * @param src_path Source path
             * @param dst_path Destination path
             * @return true on success, false on error
             */
            [[nodiscard]] bool copy_file(
                const std::string_view& src_path,
                const std::string_view& dst_path) const noexcept {
                return ptr_ && SDL_CopyStorageFile(ptr_.get(), std::string(src_path).c_str(),
                                                   std::string(dst_path).c_str());
            }

            // Path type checking helpers

            /**
             * @brief Check if path exists
             * @param path Path to check
             * @return true if exists, false otherwise
             */
            [[nodiscard]] bool exists(const std::string_view& path) const noexcept {
                auto info = get_path_info(path);
                return info.has_value() && info->type != path_type::none;
            }

            /**
             * @brief Check if path is a file
             * @param path Path to check
             * @return true if file, false otherwise
             */
            [[nodiscard]] bool is_file(const std::string_view& path) const noexcept {
                auto info = get_path_info(path);
                return info.has_value() && info->type == path_type::file;
            }

            /**
             * @brief Check if path is a directory
             * @param path Path to check
             * @return true if directory, false otherwise
             */
            [[nodiscard]] bool is_directory(const std::string_view& path) const noexcept {
                auto info = get_path_info(path);
                return info.has_value() && info->type == path_type::directory;
            }

            // Accessors
            [[nodiscard]] SDL_Storage* get() const noexcept { return ptr_.get(); }
            [[nodiscard]] explicit operator bool() const noexcept { return static_cast <bool>(ptr_); }

        private:
            storage_ptr ptr_;
    };
} // namespace sdlpp
