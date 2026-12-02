#ifndef MAPPED_FILE_H
#define MAPPED_FILE_H

#include <cstddef>
#include <string>

// RAII wrapper providing a platform-independent interface for memory-mapped files
//
// The class abstracts the operating system specific mapping APIs and exposes the mapped region through a raw pointer
class MappedFile {
public:
    // Construct a mapping object for the specified file
    MappedFile(const std::string& filepath);

    // Release any resources associated with the memory mapping
    ~MappedFile();

    // Open and memory-map the file
    // Returns true on success, false otherwise
    bool open();

    // Explicitly release the memory mapping and associated system resources
    void close();

    // Return the base address of the mapped memory region
    void* data() const { return mapped_ptr_; }

    // Return the size of the mapped file in bytes
    size_t size() const { return file_size_; }

private:
    // Path to the file to be memory-mapped
    std::string filepath_;

    // Size of the mapped file in bytes
    size_t file_size_;

    // Base address of the mapped memory region
    void* mapped_ptr_;

#ifdef _WIN32
    // Native Windows handles used by the memory mapping API
    void* hFile_;
    void* hMapping_;
#else
    // POSIX file descriptor backing the memory mapping
    int fd_;
#endif
};

#endif