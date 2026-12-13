#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

class MockUpdate {
public:
    bool begin(size_t length)
    {
        if (isRunning()) return false;
        expected = length;
        written.clear();
        installed = false;
        return true;
    }
    bool isRunning() const { return expected != 0; }
    void abort() { expected = 0; }
    size_t write(uint8_t *data, size_t length)
    {
        if (!isRunning() || length > expected - written.size()) return 0;
        written.insert(written.end(), data, data + length);
        return length;
    }
    bool end()
    {
        installed = isRunning() && written.size() == expected;
        abort();
        return installed;
    }

    size_t expected = 0;
    std::vector<uint8_t> written;
    bool installed = false;
};

inline MockUpdate Update;
