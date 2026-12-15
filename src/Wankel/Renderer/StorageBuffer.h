#pragma once

#include <cstddef>

namespace Wankel {

// A shader storage buffer (std430 `buffer` block, GL 4.3) the CPU rewrites whole; bound to an indexed binding point.
class StorageBuffer {
public:
    StorageBuffer();
    ~StorageBuffer();

    StorageBuffer(const StorageBuffer&) = delete;
    StorageBuffer& operator=(const StorageBuffer&) = delete;

    // Replaces the contents, growing the storage when `size` is larger than before.
    void SetData(const void* data, size_t size);
    // Binds it to `layout(std430, binding = N)`; binding points are context state, so this lasts until rebound.
    void BindBase(unsigned int binding) const;

private:
    unsigned int m_ID = 0;
    size_t m_Capacity = 0;
};

} // namespace Wankel
