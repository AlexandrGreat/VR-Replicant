// The game's 912 byte camera constant buffer: two sets of matrices (this frame and the previous one), row-major,
// applied as matrix * vector. Moves both cameras sideways along their own right axis.
#pragma once
#include <cmath>

constexpr unsigned kCameraBytes = 912;

// one set: view (3x4), projection, view-projection, inverse view (3x4), inverse projection, inverse view-projection
inline void ShiftSet(float* set, float shift) {
    float* view = set;
    const float* projection = set + 12;
    float* view_projection = set + 28;
    float* world = set + 44;  // inverse view: the last column is the camera position
    float* inverse = set + 72;
    const float right[3] = {world[0], world[4], world[8]};
    view[3] -= shift;
    for (int row = 0; row < 4; ++row) view_projection[row * 4 + 3] -= shift * projection[row * 4];
    for (int row = 0; row < 3; ++row) {
        world[row * 4 + 3] += shift * right[row];
        for (int column = 0; column < 4; ++column) inverse[row * 4 + column] += shift * right[row] * inverse[12 + column];
    }
}

// data: the whole buffer as 228 floats; false: it does not hold a perspective camera, nothing changed
inline bool ShiftCamera(float* data, float shift) {
    if (fabsf(data[12 + 14] + 1.0f) > 0.01f) return false;  // projection: the row that copies depth into w
    const float right[3] = {data[44], data[48], data[52]};
    ShiftSet(data, shift);
    if (fabsf(data[88 + 12 + 14] + 1.0f) < 0.01f) ShiftSet(data + 88, shift);  // the previous frame
    for (int i = 0; i < 3; ++i) data[180 + i] += shift * right[i];  // camera position
    return true;
}

// Effects (particles, fog, glows) get the camera in small buffers of their own.

// a perspective view-projection: the last two rows look the same way, which is a unit vector, and differ by the near plane
inline bool IsViewProjection(const float* m) {
    const float* row0 = m;
    const float* row2 = m + 8;
    const float* row3 = m + 12;
    float length = 0, side = 0, width = 0;
    for (int i = 0; i < 3; ++i) {
        if (!(fabsf(row2[i] - row3[i]) < 0.001f)) return false;
        length += row3[i] * row3[i];
        side += row0[i] * row3[i];
        width += row0[i] * row0[i];
    }
    const float near_plane = row3[3] - row2[3];
    return fabsf(length - 1.0f) < 0.01f && fabsf(side) < 0.01f && width > 0.04f && width < 25.0f && near_plane > 0.0005f
           && near_plane < 1.0f;
}

// 256 bytes: the view-projection comes first
inline bool ShiftViewProjection(float* m, float shift) {
    if (!IsViewProjection(m)) return false;
    m[3] -= shift * sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);  // the projection's horizontal scale
    return true;
}

// 480 bytes: view, view-projection, projection, inverse view; then the same for the previous frame at float 64
inline bool ShiftShortCamera(float* data, float shift) {
    bool found = false;
    for (int base = 0; base <= 64; base += 64) {
        float* view = data + base;
        float* view_projection = view + 12;
        const float* projection = view + 28;
        float* world = view + 44;
        if (!IsViewProjection(view_projection) || !(fabsf(projection[14] + 1.0f) < 0.01f)) continue;
        view[3] -= shift;
        for (int row = 0; row < 4; ++row) view_projection[row * 4 + 3] -= shift * projection[row * 4];
        for (int row = 0; row < 3; ++row) world[row * 4 + 3] += shift * world[row * 4];
        found |= base == 0;
    }
    return found;
}
