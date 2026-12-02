#include "../../include/io/MappedFile.h"
#include <iostream>
#include "core/MethodTrace.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#endif

MappedFile::MappedFile(const std::string& filepath)
    : filepath_(filepath),
      file_size_(0),
      mapped_ptr_(nullptr)
#ifndef _WIN32
      , fd_(-1)
#endif
{
}

bool MappedFile::open() {
    METHOD_TRACE("MappedFile::open");
#ifdef _WIN32
    // Open the file using the Windows file API with read-only access
    hFile_ = CreateFileA(filepath_.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile_ == INVALID_HANDLE_VALUE) return false;

    // Retrieve the exact file size before creating the memory mapping
    LARGE_INTEGER li;
    GetFileSizeEx(hFile_, &li);
    file_size_ = li.QuadPart;

    // Create a read-only file mapping and expose the mapped memory region
    hMapping_ = CreateFileMappingA(hFile_, NULL, PAGE_READONLY, 0, 0, NULL);
    mapped_ptr_ = MapViewOfFile(hMapping_, FILE_MAP_READ, 0, 0, 0);
#else
    // Open the file descriptor in read-only mode
    fd_ = ::open(filepath_.c_str(), O_RDONLY);
    if (fd_ == -1) return false;

    // Retrieve the file size required for the memory mapping operation
    struct stat sb;
    fstat(fd_, &sb);
    file_size_ = sb.st_size;

    // Map the file into the process address space using a private read-only mapping
    mapped_ptr_ = mmap(NULL, file_size_, PROT_READ, MAP_PRIVATE, fd_, 0);
#endif

    // The mapping is considered successful if a valid memory address was returned
    #ifdef _WIN32
        return mapped_ptr_ != nullptr;
    #else
        return mapped_ptr_ != MAP_FAILED;
    #endif
}

MappedFile::~MappedFile() {
    close();
}

void MappedFile::close() {
    METHOD_TRACE("MappedFile::close");
#ifdef _WIN32
    // Release Windows mapping resources
    if (mapped_ptr_) UnmapViewOfFile(mapped_ptr_);
    if (hMapping_) CloseHandle(hMapping_);
    if (hFile_) CloseHandle(hFile_);
#else
    // Release POSIX memory mapping resources
    if (mapped_ptr_ && mapped_ptr_ != MAP_FAILED)
        munmap(mapped_ptr_, file_size_);
    if (fd_ != -1) ::close(fd_);
#endif
}
