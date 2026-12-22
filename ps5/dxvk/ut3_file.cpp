// DXVK's util::File for the console, replacing util_file.cpp (linked ahead of the archive, whose copy is then not used).
// The original is a std::fstream that seeks to the end before every append, which flushes: a shader in the cache is some
// 150 write() calls, and a write on the title folder costs ~0.7 ms (metadata update), so the cache filled at 8 shaders a
// second. Here appends collect in memory and go out in one write at flush(); reads inside the written part skip the buffer,
// and small reads come from a 256 KiB read-ahead window (the look-up table is parsed with one read per field).
#include <cerrno>
#include <cstring>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

#include "util/util_file.h"

namespace dxvk::util {

  class PosixFile : public FileIface {

  public:

    PosixFile(const std::string& path, FileFlags flags) {
      const bool rd = flags.test(FileFlag::AllowRead);
      const bool wr = flags.test(FileFlag::AllowWrite);
      int mode = wr ? (rd ? O_RDWR : O_WRONLY) : O_RDONLY;
      if (wr && flags.test(FileFlag::Truncate))
        mode |= O_CREAT | O_TRUNC;
      m_fd = ::open(path.c_str(), mode, 0666);
      if (m_fd >= 0) {
        off_t end = ::lseek(m_fd, 0, SEEK_END);
        m_disk = end > 0 ? size_t(end) : 0u;
      }
    }

    ~PosixFile() {
      if (m_fd >= 0) {
        flushBuffer();
        ::close(m_fd);
      }
    }

    bool read(size_t offset, size_t size, void* data) {
      if (m_fd < 0)
        return false;

      auto out = reinterpret_cast<char*>(data);

      if (offset + size > logicalSize())
        return false;

      // The part that is still in memory
      if (offset + size > m_disk) {
        if (offset < m_disk && !flushBuffer())
          return false;

        if (offset >= m_disk) {
          std::memcpy(out, m_buffer.data() + (offset - m_disk), size);
          return true;
        }
      }

      // Inside the window
      if (offset >= m_winStart && offset + size <= m_winStart + m_window.size()) {
        std::memcpy(out, m_window.data() + (offset - m_winStart), size);
        return true;
      }

      if (size < WindowSize / 4u) {
        size_t want = std::min<size_t>(WindowSize, m_disk - offset);
        m_window.resize(want);

        if (!preadAll(offset, want, m_window.data())) {
          m_window.clear();
          return false;
        }

        m_winStart = offset;
        std::memcpy(out, m_window.data(), size);
        return true;
      }

      return preadAll(offset, size, out);
    }

    bool write(size_t offset, size_t size, const void* data) {
      if (m_fd < 0 || !flushBuffer())
        return false;

      m_window.clear();
      auto in = reinterpret_cast<const char*>(data);

      while (size) {
        ssize_t n = ::pwrite(m_fd, in, size, off_t(offset));

        if (n <= 0)
          return false;

        in += n;
        offset += size_t(n);
        size -= size_t(n);
        m_disk = std::max(m_disk, offset);
      }

      return true;
    }

    bool append(size_t size, const void* data) {
      if (m_fd < 0)
        return false;

      auto in = reinterpret_cast<const char*>(data);
      m_buffer.insert(m_buffer.end(), in, in + size);

      // A long batch goes out by itself
      return m_buffer.size() < FlushSize || flushBuffer();
    }

    size_t size() {
      return logicalSize();
    }

    bool status() const {
      return m_fd >= 0;
    }

    bool flush() {
      return m_fd >= 0 && flushBuffer();
    }

  private:

    static constexpr size_t WindowSize = 256u << 10;
    static constexpr size_t FlushSize  = 8u << 20;

    int                 m_fd = -1;
    size_t              m_disk = 0u;      // bytes of the file that are on disk
    std::vector<char>   m_buffer;         // appended after those, not written yet
    std::vector<char>   m_window;         // read-ahead copy of the file from m_winStart
    size_t              m_winStart = 0u;

    size_t logicalSize() const {
      return m_disk + m_buffer.size();
    }

    bool preadAll(size_t offset, size_t size, char* out) {
      while (size) {
        ssize_t n = ::pread(m_fd, out, size, off_t(offset));

        if (n < 0 && errno == EINTR)
          continue;

        if (n <= 0)
          return false;

        out += n;
        offset += size_t(n);
        size -= size_t(n);
      }

      return true;
    }

    bool flushBuffer() {
      size_t done = 0u;

      while (done < m_buffer.size()) {
        ssize_t n = ::pwrite(m_fd, m_buffer.data() + done, m_buffer.size() - done, off_t(m_disk + done));

        if (n < 0 && errno == EINTR)
          continue;

        if (n <= 0)
          return false;

        done += size_t(n);
      }

      m_disk += m_buffer.size();
      m_buffer.clear();
      return true;
    }

  };


  FileIface::~FileIface() {

  }


  File::File() {

  }

  File::File(const std::string& path, FileFlags flags)
  : m_impl(new PosixFile(path, flags)) {

  }

  File::File(File&& other)
  : m_impl(std::move(other.m_impl)) {

  }

  File& File::operator = (File&& other) {
    if (&other != this) {
      m_impl = nullptr;
      m_impl = std::move(other.m_impl);
    }

    return *this;
  }

  File::~File() {

  }

  bool File::open(const std::string& path, FileFlags flags) {
    m_impl = nullptr;
    m_impl = new PosixFile(path, flags);
    return m_impl->status();
  }

  bool File::read(size_t offset, size_t size, void* data) {
    return m_impl && m_impl->read(offset, size, data);
  }

  bool File::write(size_t offset, size_t size, const void* data) {
    return m_impl && m_impl->write(offset, size, data);
  }

  bool File::append(size_t size, const void* data) {
    return m_impl && m_impl->append(size, data);
  }

  size_t File::size() {
    if (!m_impl)
      return 0u;

    return m_impl->size();
  }

  bool File::flush() {
    return m_impl && m_impl->flush();
  }

  File::operator bool () const {
    return m_impl && m_impl->status();
  }

}
