#include "wkpch.h"
#include "StorageBuffer.h"

#include <glad/gl.h>

namespace Wankel {

StorageBuffer::StorageBuffer() {
    glGenBuffers(1, &m_ID);
}

StorageBuffer::~StorageBuffer() {
    glDeleteBuffers(1, &m_ID);
}

void StorageBuffer::SetData(const void* data, size_t size) {
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_ID);
    if (size > m_Capacity) {
        glBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)size, data, GL_DYNAMIC_DRAW);
        m_Capacity = size;
    } else {
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)size, data);
    }
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
}

void StorageBuffer::BindBase(unsigned int binding) const {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, m_ID);
}

} // namespace Wankel
