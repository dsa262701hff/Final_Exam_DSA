// ============================================================================
// WAREHOUSE INVENTORY - COMBINED INDEX BENCHMARK
// C++17
//
// Algorithms:
// 1. Linear Search
// 2. Binary Search
// 3. Hash Table
// 4. Direct Address Table (DAT)
// 5. AVL Tree
// 6. CHORD-Cache
// 7. Paged Bitmap Index (PBI)
// 8. AURA Index
// 9. KILAT v2 (Key-Indexed Line-packed Adaptive Table)
//
// Dataset : 16,384 IDs
// Queries : 100,000
// Workload: Zipf distribution
// Hit     : 75%
// Miss    : 25%
//
// Linux RSS measurement uses /proc/self/statm and fork().
// ============================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>
#include <unistd.h>
#include <sys/wait.h>

using namespace std;
using Clock = chrono::steady_clock;

static volatile uint64_t g_sink = 0;

// ============================================================================
// CONFIGURATION
// ============================================================================

constexpr uint32_t N = 16384;
constexpr uint32_t QUERY_COUNT = 100000;
constexpr uint32_t STRIDE = 1024;

constexpr double HIT_RATE = 0.75;
constexpr double ZIPF_THETA = 1.10;

constexpr size_t HOT_SIZE = 32;
constexpr int PAGE_BITS = 8;
constexpr int PAGE_SIZE = 256;

// ============================================================================
// COMMON RESULT
// ============================================================================

struct Result {
    uint64_t work = 0;
    uint64_t hits = 0;
};

struct Workload {
    vector<uint32_t> keys;
    vector<uint32_t> sorted;
    vector<uint32_t> queries;

    uint32_t maxKey = 0;
    uint64_t expectedHits = 0;
};

// ============================================================================
// ZIPF WORKLOAD GENERATOR
// ============================================================================

Workload makeWorkload() {

    Workload w;

    mt19937 rng(20261207);

    w.keys.reserve(N);

    for (uint32_t i = 1; i <= N; ++i) {
        w.keys.push_back(i * STRIDE);
    }

    w.sorted = w.keys;

    shuffle(
        w.keys.begin(),
        w.keys.end(),
        rng
    );

    w.maxKey = N * STRIDE;

    // Build Zipf CDF

    vector<double> cdf(N);

    double total = 0.0;

    for (uint32_t i = 1; i <= N; ++i) {
        total += 1.0 / pow((double)i, ZIPF_THETA);
    }

    double sum = 0.0;

    for (uint32_t i = 1; i <= N; ++i) {

        sum +=
            (1.0 / pow((double)i, ZIPF_THETA))
            / total;

        cdf[i - 1] = sum;
    }

    cdf.back() = 1.0;

    uniform_real_distribution<double> random01(0.0, 1.0);

    w.queries.reserve(QUERY_COUNT);

    const uint32_t hitCount =
        (uint32_t)(QUERY_COUNT * HIT_RATE);

    w.expectedHits = hitCount;

    // Hits follow Zipf distribution.

    for (uint32_t i = 0; i < hitCount; ++i) {

        double x = random01(rng);

        uint32_t rank = static_cast<uint32_t>(
            min<size_t>(
                lower_bound(
                    cdf.begin(),
                    cdf.end(),
                    x
                ) - cdf.begin(),
                N - 1
            )
        );

        w.queries.push_back(
            (rank + 1) * STRIDE
        );
    }

    // Misses are guaranteed absent.

    for (uint32_t i = hitCount; i < QUERY_COUNT; ++i) {

        uint32_t rank = rng() % N;

        w.queries.push_back(
            (rank + 1) * STRIDE + 1
        );
    }

    shuffle(
        w.queries.begin(),
        w.queries.end(),
        rng
    );

    return w;
}

// ============================================================================
// MEDIAN TIMER
// ============================================================================

template<class F>
double medianTime(F fn, int rounds = 7) {

    vector<double> samples;

    for (int i = 0; i < rounds; ++i) {

        auto start = Clock::now();

        uint64_t result = fn();

        auto finish = Clock::now();

        g_sink += result;

        double us =
            chrono::duration<double, micro>(
                finish - start
            ).count();

        samples.push_back(us);
    }

    sort(
        samples.begin(),
        samples.end()
    );

    return samples[samples.size() / 2];
}

// ============================================================================
// 1. LINEAR SEARCH
// ============================================================================

Result runLinear(
    const vector<uint32_t>& data,
    const vector<uint32_t>& queries
) {

    Result r;

    for (uint32_t q : queries) {

        for (uint32_t x : data) {

            ++r.work;

            if (x == q) {
                ++r.hits;
                break;
            }
        }
    }

    return r;
}

// ============================================================================
// 2. BINARY SEARCH
// ============================================================================

Result runBinary(
    const vector<uint32_t>& data,
    const vector<uint32_t>& queries
) {

    Result r;

    for (uint32_t q : queries) {

        size_t left = 0;
        size_t right = data.size();

        bool found = false;

        while (left < right) {

            size_t mid =
                left + (right - left) / 2;

            ++r.work;

            if (data[mid] == q) {

                found = true;
                break;
            }

            if (data[mid] < q) {
                left = mid + 1;
            } else {
                right = mid;
            }
        }

        r.hits += found;
    }

    return r;
}

// ============================================================================
// 3. HASH TABLE
// Open Addressing + Linear Probing + Tombstones
// ============================================================================

class HashIndex {

    enum State : uint8_t {
        EMPTY,
        USED,
        TOMB
    };

    vector<uint32_t> keys;
    vector<State> states;

    size_t mask;
    size_t count = 0;

    static uint64_t hashKey(uint32_t x) {

        uint32_t z = x;

        z ^= z >> 16;
        z *= 0x7feb352dU;

        z ^= z >> 15;
        z *= 0x846ca68bU;

        z ^= z >> 16;

        return z;
    }

public:

    explicit HashIndex(
        const vector<uint32_t>& data
    ) {

        size_t capacity = 1;

        while (capacity < data.size() * 2) {
            capacity <<= 1;
        }

        keys.resize(capacity);
        states.assign(capacity, EMPTY);

        mask = capacity - 1;

        for (uint32_t x : data) {
            insert(x);
        }
    }

    bool insert(uint32_t x) {

        size_t pos = hashKey(x) & mask;
        size_t firstTomb = keys.size();

        for (size_t i = 0; i < keys.size(); ++i) {

            size_t p = (pos + i) & mask;

            if (states[p] == USED && keys[p] == x) {
                return false;
            }

            if (states[p] == TOMB && firstTomb == keys.size()) {
                firstTomb = p;
            }

            if (states[p] == EMPTY) {

                if (firstTomb != keys.size()) {
                    p = firstTomb;
                }

                keys[p] = x;
                states[p] = USED;

                ++count;

                return true;
            }
        }

        if (firstTomb != keys.size()) {

            keys[firstTomb] = x;
            states[firstTomb] = USED;

            ++count;

            return true;
        }

        return false;
    }

    bool remove(uint32_t x) {

        size_t pos = hashKey(x) & mask;

        for (size_t i = 0; i < keys.size(); ++i) {

            size_t p = (pos + i) & mask;

            if (states[p] == EMPTY) {
                return false;
            }

            if (states[p] == USED && keys[p] == x) {

                states[p] = TOMB;

                --count;

                return true;
            }
        }

        return false;
    }

    bool contains(
        uint32_t x,
        uint64_t& work
    ) const {

        size_t pos = hashKey(x) & mask;

        for (size_t i = 0; i < keys.size(); ++i) {

            ++work;

            size_t p = (pos + i) & mask;

            if (states[p] == EMPTY) {
                return false;
            }

            if (states[p] == USED && keys[p] == x) {
                return true;
            }
        }

        return false;
    }

    size_t bytes() const {

        return
            keys.capacity() * sizeof(uint32_t) +
            states.capacity() * sizeof(State);
    }
};

// ============================================================================
// 4. DIRECT ADDRESS TABLE
// ============================================================================

class DirectAddress {

    vector<uint8_t> table;

public:

    explicit DirectAddress(uint32_t maxKey) {

        table.assign(
            (size_t)maxKey + 2,
            0
        );
    }

    void insert(uint32_t x) {

        if (x < table.size()) {
            table[x] = 1;
        }
    }

    void remove(uint32_t x) {

        if (x < table.size()) {
            table[x] = 0;
        }
    }

    bool contains(
        uint32_t x,
        uint64_t& work
    ) const {

        ++work;

        if (x >= table.size()) {
            return false;
        }

        return table[x] != 0;
    }

    size_t bytes() const {
        return table.capacity() * sizeof(uint8_t);
    }
};

// ============================================================================
// 5. AVL TREE
// ============================================================================

class AVLTree {

    struct Node {

        uint32_t key;

        int height;

        Node* left;
        Node* right;

        explicit Node(uint32_t x)
            : key(x),
              height(1),
              left(nullptr),
              right(nullptr) {}
    };

    Node* root = nullptr;

    size_t nodeCount = 0;

    int height(Node* n) const {
        return n ? n->height : 0;
    }

    int balance(Node* n) const {
        return n ? height(n->left) - height(n->right) : 0;
    }

    void update(Node* n) {

        n->height =
            1 + max(
                height(n->left),
                height(n->right)
            );
    }

    Node* rotateRight(Node* y) {

        Node* x = y->left;
        Node* t = x->right;

        x->right = y;
        y->left = t;

        update(y);
        update(x);

        return x;
    }

    Node* rotateLeft(Node* x) {

        Node* y = x->right;
        Node* t = y->left;

        y->left = x;
        x->right = t;

        update(x);
        update(y);

        return y;
    }

    Node* rebalance(Node* n) {

        update(n);

        int b = balance(n);

        if (b > 1) {

            if (balance(n->left) < 0) {
                n->left = rotateLeft(n->left);
            }

            return rotateRight(n);
        }

        if (b < -1) {

            if (balance(n->right) > 0) {
                n->right = rotateRight(n->right);
            }

            return rotateLeft(n);
        }

        return n;
    }

    Node* insertRec(Node* n, uint32_t x) {

        if (!n) {

            ++nodeCount;

            return new Node(x);
        }

        if (x < n->key) {
            n->left = insertRec(n->left, x);
        }
        else if (x > n->key) {
            n->right = insertRec(n->right, x);
        }
        else {
            return n;
        }

        return rebalance(n);
    }

    Node* minNode(Node* n) const {

        while (n->left) {
            n = n->left;
        }

        return n;
    }

    Node* removeRec(Node* n, uint32_t x) {

        if (!n) return nullptr;

        if (x < n->key) {
            n->left = removeRec(n->left, x);
        }
        else if (x > n->key) {
            n->right = removeRec(n->right, x);
        }
        else {

            if (!n->left || !n->right) {

                Node* child =
                    n->left ? n->left : n->right;

                delete n;

                --nodeCount;

                return child;
            }

            Node* successor = minNode(n->right);

            n->key = successor->key;

            n->right =
                removeRec(n->right, successor->key);
        }

        return rebalance(n);
    }

    void destroy(Node* n) {

        if (!n) return;

        destroy(n->left);
        destroy(n->right);

        delete n;
    }

public:

    AVLTree() = default;
    AVLTree(const AVLTree&) = delete;
    AVLTree& operator=(const AVLTree&) = delete;

    ~AVLTree() {
        destroy(root);
    }

    void insert(uint32_t x) {
        root = insertRec(root, x);
    }

    void remove(uint32_t x) {
        root = removeRec(root, x);
    }

    bool contains(
        uint32_t x,
        uint64_t& work
    ) const {

        Node* cur = root;

        while (cur) {

            ++work;

            if (cur->key == x) {
                return true;
            }

            cur =
                x < cur->key
                ? cur->left
                : cur->right;
        }

        return false;
    }

    int64_t lowerBound(
        uint32_t x,
        uint64_t& work
    ) const {

        Node* cur = root;

        int64_t answer = -1;

        while (cur) {

            ++work;

            if (cur->key >= x) {

                answer = cur->key;

                cur = cur->left;
            }
            else {
                cur = cur->right;
            }
        }

        return answer;
    }

    size_t bytes() const {

        return nodeCount * sizeof(Node);
    }
};

// ============================================================================
// 6. CHORD-CACHE INDEX
//
// Tier 1: FIFO Hot Ring (32 entries)
// Tier 2: Sparse 256-bit Zone Pages
// Tier 3: AVL ordered index
//
// SKU Trie is a separate alphanumeric workload and is not included in
// numeric exact-lookup timing.
// ============================================================================

class CHORDIndex {

    struct BitPage {
        array<uint64_t, 4> bits{};
    };

    unordered_map<uint32_t, BitPage> pages;

    vector<int64_t> hotRing;

    size_t cursor = 0;

    AVLTree ordered;

public:

    CHORDIndex()
        : hotRing(HOT_SIZE, -1) {}

    void insert(uint32_t x) {

        uint32_t page = x >> PAGE_BITS;

        uint32_t offset = x & 255;

        pages[page].bits[offset >> 6] |=
            1ULL << (offset & 63);

        ordered.insert(x);
    }

    void remove(uint32_t x) {

        uint32_t page = x >> PAGE_BITS;

        uint32_t offset = x & 255;

        auto it = pages.find(page);

        if (it != pages.end()) {

            it->second.bits[offset >> 6] &=
                ~(1ULL << (offset & 63));
        }

        for (auto& h : hotRing) {

            if (h == x) {
                h = -1;
            }
        }

        ordered.remove(x);
    }

    void replace(uint32_t oldKey, uint32_t newKey) {

        remove(oldKey);
        insert(newKey);
    }

    bool contains(
        uint32_t x,
        uint64_t& work
    ) {

        // FIFO hot ring

        for (int64_t h : hotRing) {

            ++work;

            if (h == x) {
                return true;
            }
        }

        // Bitmap page

        ++work;

        auto it = pages.find(x >> PAGE_BITS);

        if (it == pages.end()) {
            return false;
        }

        uint32_t offset = x & 255;

        ++work;

        bool found =
            (it->second.bits[offset >> 6] >>
             (offset & 63)) & 1ULL;

        if (found) {

            hotRing[cursor] = x;

            cursor = (cursor + 1) % HOT_SIZE;
        }

        return found;
    }

    int64_t lowerBound(
        uint32_t x,
        uint64_t& work
    ) const {
        return ordered.lowerBound(x, work);
    }

    size_t bytes() const {

        return
            pages.size() *
            (sizeof(uint32_t) + sizeof(BitPage))
            +
            pages.bucket_count() * sizeof(void*)
            +
            hotRing.capacity() * sizeof(int64_t)
            +
            ordered.bytes();
    }
};

// ============================================================================
// 7. PAGED BITMAP INDEX (PBI)
//
// Level 1: Directory
// Level 2: 256-bit pages
// Level 3: Summary bitmap
// ============================================================================

class PBIIndex {

    struct Page {
        array<uint64_t, 4> bits{};
    };

    vector<int32_t> directory;

    vector<unique_ptr<Page>> pages;

    vector<uint64_t> summary;

    vector<int32_t> freePages;

    size_t activePages = 0;

    bool getBit(
        uint32_t key,
        uint64_t& work
    ) const {

        uint32_t page = key >> 8;

        if (page >= directory.size()) {
            ++work;
            return false;
        }

        ++work;

        int32_t id = directory[page];

        if (id < 0) {
            return false;
        }

        ++work;

        uint32_t offset = key & 255;

        return
            (pages[id]->bits[offset >> 6] >>
             (offset & 63)) & 1ULL;
    }

    void updateSummary(uint32_t page) {

        uint32_t word = page >> 6;

        uint32_t bit = page & 63;

        bool active = directory[page] >= 0;

        if (active) {
            summary[word] |= 1ULL << bit;
        }
        else {
            summary[word] &= ~(1ULL << bit);
        }
    }

public:

    explicit PBIIndex(uint32_t maxKey) {

        size_t directorySize =
            (maxKey >> 8) + 1;

        directory.assign(directorySize, -1);

        summary.assign(
            (directorySize + 63) / 64,
            0
        );
    }

    bool insert(uint32_t key) {

        uint32_t page = key >> 8;

        uint32_t offset = key & 255;

        if (page >= directory.size()) {
            return false;
        }

        if (directory[page] < 0) {

            int32_t id;

            if (!freePages.empty()) {

                id = freePages.back();

                freePages.pop_back();

                pages[id] = make_unique<Page>();
            }
            else {

                id = (int32_t)pages.size();

                pages.push_back(make_unique<Page>());
            }

            directory[page] = id;

            ++activePages;

            updateSummary(page);
        }

        Page& p = *pages[directory[page]];

        uint64_t mask = 1ULL << (offset & 63);

        uint64_t& word = p.bits[offset >> 6];

        if (word & mask) {
            return false;
        }

        word |= mask;

        return true;
    }

    bool remove(uint32_t key) {

        uint32_t page = key >> 8;

        uint32_t offset = key & 255;

        if (page >= directory.size()) {
            return false;
        }

        int32_t id = directory[page];

        if (id < 0) {
            return false;
        }

        Page& p = *pages[id];

        uint64_t mask = 1ULL << (offset & 63);

        uint64_t& word = p.bits[offset >> 6];

        if (!(word & mask)) {
            return false;
        }

        word &= ~mask;

        bool empty = true;

        for (uint64_t x : p.bits) {
            if (x) {
                empty = false;
                break;
            }
        }

        if (empty) {

            directory[page] = -1;

            pages[id].reset();

            freePages.push_back(id);

            --activePages;

            updateSummary(page);
        }

        return true;
    }

    bool contains(
        uint32_t key,
        uint64_t& work
    ) const {
        return getBit(key, work);
    }

    int64_t lowerBound(
        uint32_t key,
        uint64_t& work
    ) const {

        uint32_t page = key >> 8;

        uint32_t offset = key & 255;

        if (page >= directory.size()) {
            return -1;
        }

        // Search current page first.

        if (directory[page] >= 0) {

            ++work;

            const Page& p = *pages[directory[page]];

            uint32_t wordIndex = offset >> 6;

            uint32_t bitOffset = offset & 63;

            uint64_t word =
                p.bits[wordIndex] &
                (~0ULL << bitOffset);

            ++work;

            if (word) {

                uint32_t bit =
                    __builtin_ctzll(word);

                return
                    (int64_t)page * 256 +
                    wordIndex * 64 +
                    bit;
            }

            for (uint32_t i = wordIndex + 1; i < 4; ++i) {

                ++work;

                if (p.bits[i]) {

                    return
                        (int64_t)page * 256 +
                        i * 64 +
                        __builtin_ctzll(p.bits[i]);
                }
            }
        }

        // Search summary for next active page.

        uint32_t startWord = page >> 6;

        for (uint32_t i = startWord; i < summary.size(); ++i) {

            ++work;

            uint64_t word = summary[i];

            if (i == startWord) {

                uint32_t bit = (page & 63) + 1;

                if (bit < 64) {
                    word &= (~0ULL << bit);
                }
                else {
                    word = 0;
                }
            }

            if (!word) {
                continue;
            }

            uint32_t nextPage =
                i * 64 + __builtin_ctzll(word);

            if (nextPage >= directory.size()) {
                return -1;
            }

            int32_t id = directory[nextPage];

            if (id < 0) {
                continue;
            }

            ++work;

            const Page& p = *pages[id];

            for (uint32_t j = 0; j < 4; ++j) {

                ++work;

                if (p.bits[j]) {

                    return
                        (int64_t)nextPage * 256 +
                        j * 64 +
                        __builtin_ctzll(p.bits[j]);
                }
            }
        }

        return -1;
    }

    size_t bytes() const {

        size_t n = 0;

        n += directory.capacity() * sizeof(int32_t);

        n += summary.capacity() * sizeof(uint64_t);

        n += pages.capacity() * sizeof(unique_ptr<Page>);

        n += freePages.capacity() * sizeof(int32_t);

        n += activePages * sizeof(Page);

        return n;
    }
};

// ============================================================================
// 8. AURA INDEX
//
// Sparse page -> Dense bitmap conversion
// Promotion threshold: 64 entries
// Hot cache: LRU, 32 entries
// Frequency promotion: 3 successful lookups
// ============================================================================

class AURAIndex {

    struct Page {

        bool dense = false;

        vector<uint8_t> sparse;

        array<uint64_t, 4> bits{};

        size_t count = 0;

        bool contains(
            uint8_t offset,
            uint64_t& work
        ) const {

            ++work;

            if (dense) {

                return
                    (bits[offset >> 6] >>
                     (offset & 63)) & 1ULL;
            }

            return binary_search(
                sparse.begin(),
                sparse.end(),
                offset
            );
        }

        bool insert(uint8_t offset) {

            if (dense) {

                uint64_t mask =
                    1ULL << (offset & 63);

                uint64_t& word =
                    bits[offset >> 6];

                if (!(word & mask)) {

                    word |= mask;

                    ++count;

                    return true;
                }

                return false;
            }

            auto it = lower_bound(
                sparse.begin(),
                sparse.end(),
                offset
            );

            if (it != sparse.end() && *it == offset) {
                return false;
            }

            sparse.insert(it, offset);

            ++count;

            if (count >= 64) {

                for (uint8_t x : sparse) {

                    bits[x >> 6] |=
                        1ULL << (x & 63);
                }

                vector<uint8_t>().swap(sparse);

                dense = true;
            }

            return true;
        }

        bool remove(uint8_t offset) {

            if (dense) {

                uint64_t mask =
                    1ULL << (offset & 63);

                uint64_t& word =
                    bits[offset >> 6];

                if (!(word & mask)) {
                    return false;
                }

                word &= ~mask;

                --count;

                return true;
            }

            auto it = lower_bound(
                sparse.begin(),
                sparse.end(),
                offset
            );

            if (it == sparse.end() || *it != offset) {
                return false;
            }

            sparse.erase(it);

            --count;

            return true;
        }

        size_t bytes() const {
            // When dense == true, `bits` is already counted in sizeof(Page).
            return dense
                ? 0
                : sparse.capacity() * sizeof(uint8_t);
        }
    };

    struct Hot {
        uint32_t key = 0;
        uint64_t stamp = 0;
        bool valid = false;
    };

    unordered_map<uint32_t, Page> pages;

    unordered_map<uint32_t, uint8_t> frequency;

    array<Hot, HOT_SIZE> hot{};

    uint64_t tick = 0;

    void promote(uint32_t key) {

        // Update an existing cache entry.

        for (auto& h : hot) {

            if (h.valid && h.key == key) {

                h.stamp = ++tick;

                return;
            }
        }

        // Find an invalid entry first.

        for (auto& h : hot) {

            if (!h.valid) {

                h = {key, ++tick, true};

                return;
            }
        }

        // Otherwise replace the least recently used key.

        auto it = min_element(
            hot.begin(),
            hot.end(),
            [](const Hot& a, const Hot& b) {
                return a.stamp < b.stamp;
            }
        );

        *it = {key, ++tick, true};
    }

public:

    explicit AURAIndex(
        const vector<uint32_t>& keys
    ) {

        for (uint32_t x : keys) {

            pages[x >> 8].insert(
                (uint8_t)(x & 255)
            );
        }
    }

    bool insert(uint32_t key) {

        return pages[key >> 8].insert(
            (uint8_t)(key & 255)
        );
    }

    bool remove(uint32_t key) {

        auto it = pages.find(key >> 8);

        if (it == pages.end()) {
            return false;
        }

        bool result = it->second.remove(
            (uint8_t)(key & 255)
        );

        if (result) {

            for (auto& h : hot) {

                if (h.valid && h.key == key) {
                    h.valid = false;
                }
            }
        }

        return result;
    }

    bool contains(
        uint32_t key,
        uint64_t& work
    ) {

        // LRU cache lookup.

        for (auto& h : hot) {

            ++work;

            if (h.valid && h.key == key) {

                h.stamp = ++tick;

                return true;
            }
        }

        // Page lookup.

        ++work;

        auto it = pages.find(key >> 8);

        if (it == pages.end()) {
            return false;
        }

        bool found = it->second.contains(
            (uint8_t)(key & 255),
            work
        );

        if (found) {

            uint8_t& f = frequency[key];

            if (f < 3) {
                ++f;
            }

            if (f >= 3) {
                promote(key);
            }
        }

        return found;
    }

    size_t bytes() const {

        size_t n = 0;

        n +=
            pages.size() *
            sizeof(pair<const uint32_t, Page>);

        n += pages.bucket_count() * sizeof(void*);

        for (const auto& p : pages) {
            n += p.second.bytes();
        }

        n +=
            frequency.size() *
            sizeof(pair<const uint32_t, uint8_t>);

        n += frequency.bucket_count() * sizeof(void*);

        n += HOT_SIZE * sizeof(Hot);

        return n;
    }
};

// ============================================================================
// 9. KILAT v2 (Key-Indexed Line-packed Adaptive Table)
//
// Layer 1 (Exact): Single-array Fibonacci-hashed table + Backward-Shift
//                  deletion (ZERO states[], ZERO tombstones, ZERO branchy
//                  software hot cache).
// Layer 2 (Order): Radix-Prefix Offset-Guided Sorted Array (4096 buckets,
//                  constant +16 KiB overhead regardless of maxKey,
//                  guarded O(log N) fallback for extreme skew).
// Total memory at N=16,384: ~208 KiB (independent of maxKey/STRIDE).
// ============================================================================

class KILATv2Index {

    static constexpr uint32_t EMPTY = numeric_limits<uint32_t>::max();
    static constexpr size_t HINT_BITS = 12;
    static constexpr size_t HINT_SIZE = 1ULL << HINT_BITS; // 4096 buckets
    static constexpr uint32_t LINEAR_THRESHOLD = 16;

    // Layer 1: Single-array tombstone-free hash table
    vector<uint32_t> table;
    size_t mask = 0;
    size_t count = 0;
    int shiftBits = 0;
    bool hasMaxKey = false;

    // Layer 2: Lazy Radix-Prefix Sorted Index
    mutable vector<uint32_t> sorted;
    mutable array<uint32_t, HINT_SIZE + 1> off{};
    mutable uint32_t base = 0;
    mutable uint8_t hintShift = 0;
    mutable bool orderedDirty = true;

    static inline size_t homeSlot(uint32_t x, int sBits) {
        return static_cast<uint32_t>(x * 0x9e3779b1U) >> sBits;
    }

    void rawInsert(uint32_t x) {
        size_t p = homeSlot(x, shiftBits);
        while (table[p] != EMPTY) p = (p + 1) & mask;
        table[p] = x;
    }

    void grow() {
        vector<uint32_t> old = move(table);
        size_t newCap = old.size() * 2;
        table.assign(newCap, EMPTY);
        mask = newCap - 1;
        shiftBits = 32 - __builtin_ctzll(newCap);
        for (uint32_t x : old) {
            if (x != EMPTY) rawInsert(x);
        }
    }

    void rebuildOrdered() const {
        sorted.clear();
        sorted.reserve(count);
        for (uint32_t x : table) {
            if (x != EMPTY) sorted.push_back(x);
        }
        if (hasMaxKey) sorted.push_back(EMPTY);
        sort(sorted.begin(), sorted.end());

        off.fill(0);
        if (!sorted.empty()) {
            base = sorted.front();
            uint32_t span = sorted.back() - base;
            hintShift = 0;
            while (hintShift < 31 && (span >> hintShift) >= HINT_SIZE) {
                ++hintShift;
            }
            size_t pos = 0;
            for (size_t b = 0; b < HINT_SIZE; ++b) {
                off[b] = static_cast<uint32_t>(pos);
                while (pos < sorted.size() && ((sorted[pos] - base) >> hintShift) == b) {
                    ++pos;
                }
            }
            off[HINT_SIZE] = static_cast<uint32_t>(sorted.size());
        }
        orderedDirty = false;
    }

public:

    explicit KILATv2Index(size_t reserveKeys = 16) {
        size_t cap = 16;
        while (cap < reserveKeys * 2) cap <<= 1;
        table.assign(cap, EMPTY);
        mask = cap - 1;
        shiftBits = 32 - __builtin_ctzll(cap);
    }

    explicit KILATv2Index(const vector<uint32_t>& keys)
        : KILATv2Index(keys.size()) {
        for (uint32_t x : keys) insert(x);
        rebuildOrdered();
    }

    bool insert(uint32_t x) {
        if (x == EMPTY) {
            if (hasMaxKey) return false;
            hasMaxKey = true;
            ++count;
            orderedDirty = true;
            return true;
        }
        if ((count + 1) * 2 > table.size()) grow();
        size_t p = homeSlot(x, shiftBits);
        while (true) {
            uint32_t cur = table[p];
            if (cur == x) return false;
            if (cur == EMPTY) {
                table[p] = x;
                ++count;
                orderedDirty = true;
                return true;
            }
            p = (p + 1) & mask;
        }
    }

    bool remove(uint32_t x) {
        if (x == EMPTY) {
            if (!hasMaxKey) return false;
            hasMaxKey = false;
            --count;
            orderedDirty = true;
            return true;
        }
        size_t p = homeSlot(x, shiftBits);
        while (true) {
            uint32_t cur = table[p];
            if (cur == EMPTY) return false;
            if (cur == x) break;
            p = (p + 1) & mask;
        }
        // Circular backward-shift deletion (tombstone-free)
        size_t hole = p;
        size_t cur = (hole + 1) & mask;
        while (table[cur] != EMPTY) {
            size_t home = homeSlot(table[cur], shiftBits);
            if (((cur - home) & mask) >= ((cur - hole) & mask)) {
                table[hole] = table[cur];
                hole = cur;
            }
            cur = (cur + 1) & mask;
        }
        table[hole] = EMPTY;
        --count;
        orderedDirty = true;
        return true;
    }

    inline bool contains(uint32_t x, uint64_t& work) const {
        if (x == EMPTY) {
            ++work;
            return hasMaxKey;
        }
        size_t p = homeSlot(x, shiftBits);
        while (true) {
            ++work;
            uint32_t cur = table[p];
            if (cur == x) return true;
            if (cur == EMPTY) return false;
            p = (p + 1) & mask;
        }
    }

    inline int64_t lowerBound(uint32_t q, uint64_t& work) const {
        if (orderedDirty) rebuildOrdered();
        if (sorted.empty()) { ++work; return -1; }
        if (q <= base) { ++work; return static_cast<int64_t>(base); }

        uint32_t b = (q - base) >> hintShift;
        if (b >= HINT_SIZE) { ++work; return -1; }

        uint32_t lo = off[b];
        uint32_t hi = off[b + 1];
        if (lo == hi) {
            ++work;
            return (lo < sorted.size()) ? static_cast<int64_t>(sorted[lo]) : -1;
        }
        if (hi - lo <= LINEAR_THRESHOLD) {
            for (uint32_t i = lo; i < hi; ++i) {
                ++work;
                if (sorted[i] >= q) return static_cast<int64_t>(sorted[i]);
            }
            return (hi < sorted.size()) ? static_cast<int64_t>(sorted[hi]) : -1;
        }
        // Extreme-skew fallback: guaranteed O(log N) with exact comparison count
        uint32_t left = lo;
        uint32_t right = hi;
        while (left < right) {
            uint32_t mid = left + (right - left) / 2;
            ++work;
            if (sorted[mid] < q) {
                left = mid + 1;
            }
            else {
                right = mid;
            }
        }
        return (left < sorted.size()) ? static_cast<int64_t>(sorted[left]) : -1;
    }

    size_t bytes() const {
        return table.capacity() * sizeof(uint32_t)
             + sorted.capacity() * sizeof(uint32_t)
             + sizeof(off);
    }
};

// ============================================================================
// RSS MEMORY - LINUX
// Measures resident memory delta while the built object is still alive.
// ============================================================================

size_t getRSS() {

    ifstream f("/proc/self/statm");

    size_t total = 0;
    size_t resident = 0;

    f >> total >> resident;

    return resident * (size_t)sysconf(_SC_PAGESIZE);
}

template<class Builder>
long long measureRSS(Builder builder) {

    int fd[2];

    if (pipe(fd) != 0) {
        return -1;
    }

    pid_t pid = fork();

    if (pid < 0) {

        close(fd[0]);
        close(fd[1]);

        return -1;
    }

    if (pid == 0) {

        close(fd[0]);

        size_t before = getRSS();

        // Keep the built structure alive until after getRSS() is sampled.
        auto obj = builder();

        size_t after = getRSS();

        g_sink += (uint64_t)(uintptr_t)&obj;

        long long delta =
            (long long)after -
            (long long)before;

        (void)!write(fd[1], &delta, sizeof(delta));

        close(fd[1]);

        _exit(0);
    }

    close(fd[1]);

    long long result = -1;

    (void)!read(fd[0], &result, sizeof(result));

    close(fd[0]);

    int status = 0;

    waitpid(pid, &status, 0);

    return result;
}

// ============================================================================
// RESULT PRINTING
// ============================================================================

void printRow(
    const string& name,
    const Result& r,
    double timeUs
) {

    cout << left
         << setw(18) << name
         << right
         << setw(14) << r.work
         << setw(14) << fixed << setprecision(2)
         << timeUs / 1000.0
         << setw(14) << r.hits
         << setw(14) << (QUERY_COUNT - r.hits)
         << "\n";
}

// ============================================================================
// MAIN
// ============================================================================

int main() {

    ios::sync_with_stdio(false);

    cin.tie(nullptr);

    Workload wl = makeWorkload();

    cout << "\n";
    cout << "============================================================\n";
    cout << "       WAREHOUSE INVENTORY INDEX BENCHMARK C++17\n";
    cout << "============================================================\n";

    cout << "Dataset       : " << N << " IDs\n";
    cout << "Query count   : " << QUERY_COUNT << "\n";
    cout << "Distribution  : Zipf\n";
    cout << "Zipf theta    : " << ZIPF_THETA << "\n";
    cout << "Hit rate      : " << HIT_RATE * 100 << "%\n";
    cout << "Miss rate     : " << (1.0 - HIT_RATE) * 100 << "%\n";
    cout << "ID stride     : " << STRIDE << "\n";

    cout << "\nAll algorithms receive the same query sequence.\n";

    // ========================================================================
    // MEASURE RSS EARLY (before other indexes and dynamicTest warm the heap)
    // ========================================================================

    long long rssLinear = measureRSS([&]() {
        return make_unique<vector<uint32_t>>(wl.keys);
    });

    long long rssBinary = measureRSS([&]() {
        return make_unique<vector<uint32_t>>(wl.sorted);
    });

    long long rssHash = measureRSS([&]() {
        return make_unique<HashIndex>(wl.keys);
    });

    long long rssDAT = measureRSS([&]() {
        auto d = make_unique<DirectAddress>(wl.maxKey);
        for (uint32_t k : wl.keys) {
            d->insert(k);
        }
        return d;
    });

    long long rssAVL = measureRSS([&]() {
        auto a = make_unique<AVLTree>();
        for (uint32_t k : wl.keys) {
            a->insert(k);
        }
        return a;
    });

    long long rssCHORD = measureRSS([&]() {
        auto c = make_unique<CHORDIndex>();
        for (uint32_t k : wl.keys) {
            c->insert(k);
        }
        return c;
    });

    long long rssPBI = measureRSS([&]() {
        auto p = make_unique<PBIIndex>(wl.maxKey);
        for (uint32_t k : wl.keys) {
            p->insert(k);
        }
        return p;
    });

    long long rssAURA = measureRSS([&]() {
        return make_unique<AURAIndex>(wl.keys);
    });

    long long rssKILAT = measureRSS([&]() {
        return make_unique<KILATv2Index>(wl.keys);
    });

    // ========================================================================
    // BUILD INDEXES
    // ========================================================================

    HashIndex hash(wl.keys);

    DirectAddress dat(wl.maxKey);

    AVLTree avl;

    CHORDIndex chord;

    PBIIndex pbi(wl.maxKey);

    AURAIndex aura(wl.keys);

    KILATv2Index kilat(wl.keys);

    for (uint32_t x : wl.keys) {

        dat.insert(x);

        avl.insert(x);

        chord.insert(x);

        pbi.insert(x);
    }

    // ========================================================================
    // CORRECTNESS + WORK UNITS
    // ========================================================================

    Result linearResult =
        runLinear(wl.keys, wl.queries);

    Result binaryResult =
        runBinary(wl.sorted, wl.queries);

    Result hashResult;
    Result datResult;
    Result avlResult;
    Result chordResult;
    Result pbiResult;
    Result auraResult;
    Result kilatResult;

    for (uint32_t q : wl.queries) {

        uint64_t work = 0;

        hashResult.hits += hash.contains(q, work);
        hashResult.work += work;

        work = 0;

        datResult.hits += dat.contains(q, work);
        datResult.work += work;

        work = 0;

        avlResult.hits += avl.contains(q, work);
        avlResult.work += work;

        work = 0;

        chordResult.hits += chord.contains(q, work);
        chordResult.work += work;

        work = 0;

        pbiResult.hits += pbi.contains(q, work);
        pbiResult.work += work;

        work = 0;

        auraResult.hits += aura.contains(q, work);
        auraResult.work += work;

        work = 0;

        kilatResult.hits += kilat.contains(q, work);
        kilatResult.work += work;
    }

    // Verify all algorithms.

    bool correct =
        linearResult.hits == wl.expectedHits &&
        binaryResult.hits == wl.expectedHits &&
        hashResult.hits == wl.expectedHits &&
        datResult.hits == wl.expectedHits &&
        avlResult.hits == wl.expectedHits &&
        chordResult.hits == wl.expectedHits &&
        pbiResult.hits == wl.expectedHits &&
        auraResult.hits == wl.expectedHits &&
        kilatResult.hits == wl.expectedHits;

    if (!correct) {

        cerr << "\nCORRECTNESS ERROR!\n";

        return 1;
    }

    // ========================================================================
    // TIMING
    //
    // Fresh index instances are used for mutable caches.
    // Build time is excluded from lookup timing.
    // ========================================================================

    HashIndex hashTimed(wl.keys);

    DirectAddress datTimed(wl.maxKey);

    AVLTree avlTimed;

    CHORDIndex chordTimed;

    PBIIndex pbiTimed(wl.maxKey);

    AURAIndex auraTimed(wl.keys);

    KILATv2Index kilatTimed(wl.keys);

    for (uint32_t x : wl.keys) {

        datTimed.insert(x);

        avlTimed.insert(x);

        chordTimed.insert(x);

        pbiTimed.insert(x);
    }

    double tLinear = medianTime([&]() {

        return runLinear(
            wl.keys,
            wl.queries
        ).hits;
    });

    double tBinary = medianTime([&]() {

        return runBinary(
            wl.sorted,
            wl.queries
        ).hits;
    });

    double tHash = medianTime([&]() {

        uint64_t work = 0;
        uint64_t hits = 0;

        for (uint32_t q : wl.queries) {
            hits += hashTimed.contains(q, work);
        }

        return hits;
    });

    double tDAT = medianTime([&]() {

        uint64_t work = 0;
        uint64_t hits = 0;

        for (uint32_t q : wl.queries) {
            hits += datTimed.contains(q, work);
        }

        return hits;
    });

    double tAVL = medianTime([&]() {

        uint64_t work = 0;
        uint64_t hits = 0;

        for (uint32_t q : wl.queries) {
            hits += avlTimed.contains(q, work);
        }

        return hits;
    });

    double tCHORD = medianTime([&]() {

        uint64_t work = 0;
        uint64_t hits = 0;

        for (uint32_t q : wl.queries) {
            hits += chordTimed.contains(q, work);
        }

        return hits;
    });

    double tPBI = medianTime([&]() {

        uint64_t work = 0;
        uint64_t hits = 0;

        for (uint32_t q : wl.queries) {
            hits += pbiTimed.contains(q, work);
        }

        return hits;
    });

    double tAURA = medianTime([&]() {

        uint64_t work = 0;
        uint64_t hits = 0;

        for (uint32_t q : wl.queries) {
            hits += auraTimed.contains(q, work);
        }

        return hits;
    });

    double tKILAT = medianTime([&]() {

        uint64_t work = 0;
        uint64_t hits = 0;

        for (uint32_t q : wl.queries) {
            hits += kilatTimed.contains(q, work);
        }

        return hits;
    });

    // ========================================================================
    // 1. EXACT LOOKUP PERFORMANCE
    // ========================================================================

    cout << "\n";
    cout << "============================================================\n";
    cout << "1. EXACT LOOKUP PERFORMANCE\n";
    cout << "============================================================\n";

    cout << left
         << setw(18) << "Algorithm"
         << right
         << setw(14) << "Work Units"
         << setw(14) << "Time(ms)"
         << setw(14) << "Hits"
         << setw(14) << "Misses"
         << "\n";

    cout << string(74, '-') << "\n";

    printRow("Linear", linearResult, tLinear);

    printRow("Binary", binaryResult, tBinary);

    printRow("Hash", hashResult, tHash);

    printRow("Direct Address", datResult, tDAT);

    printRow("AVL", avlResult, tAVL);

    printRow("CHORD-Cache", chordResult, tCHORD);

    printRow("PBI", pbiResult, tPBI);

    printRow("AURA", auraResult, tAURA);

    printRow("KILAT v2", kilatResult, tKILAT);

    // ========================================================================
    // 2. ORDERED LOOKUP
    // lowerBound: smallest key >= query
    // ========================================================================

    cout << "\n";
    cout << "============================================================\n";
    cout << "2. ORDERED LOOKUP - LOWER BOUND\n";
    cout << "============================================================\n";

    uint64_t workAVL = 0;
    uint64_t workCHORD = 0;
    uint64_t workPBI = 0;
    uint64_t workKILAT = 0;
    uint64_t workBinary = 0;

    for (uint32_t q : wl.queries) {

        int64_t expected = -1;

        size_t left = 0;
        size_t right = wl.sorted.size();

        while (left < right) {
            size_t mid = left + (right - left) / 2;
            ++workBinary;
            if (wl.sorted[mid] < q) {
                left = mid + 1;
            }
            else {
                right = mid;
            }
        }

        if (left < wl.sorted.size()) {
            expected = wl.sorted[left];
        }

        int64_t a = avl.lowerBound(q, workAVL);

        int64_t c = chord.lowerBound(q, workCHORD);

        int64_t p = pbi.lowerBound(q, workPBI);

        int64_t k = kilat.lowerBound(q, workKILAT);

        if (a != expected || c != expected || p != expected || k != expected) {

            cerr << "Ordered lookup mismatch!\n";

            return 2;
        }
    }

    double tOrderedBinary = medianTime([&]() {

        uint64_t sum = 0;

        for (uint32_t q : wl.queries) {

            auto it = lower_bound(
                wl.sorted.begin(),
                wl.sorted.end(),
                q
            );

            if (it != wl.sorted.end()) {
                sum += *it;
            }
        }

        return sum;
    });

    double tOrderedAVL = medianTime([&]() {

        uint64_t sum = 0;
        uint64_t work = 0;

        for (uint32_t q : wl.queries) {

            int64_t x = avl.lowerBound(q, work);

            if (x >= 0) {
                sum += x;
            }
        }

        return sum;
    });

    double tOrderedCHORD = medianTime([&]() {

        uint64_t sum = 0;
        uint64_t work = 0;

        for (uint32_t q : wl.queries) {

            int64_t x = chord.lowerBound(q, work);

            if (x >= 0) {
                sum += x;
            }
        }

        return sum;
    });

    double tOrderedPBI = medianTime([&]() {

        uint64_t sum = 0;
        uint64_t work = 0;

        for (uint32_t q : wl.queries) {

            int64_t x = pbi.lowerBound(q, work);

            if (x >= 0) {
                sum += x;
            }
        }

        return sum;
    });

    double tOrderedKILAT = medianTime([&]() {

        uint64_t sum = 0;
        uint64_t work = 0;

        for (uint32_t q : wl.queries) {

            int64_t x = kilat.lowerBound(q, work);

            if (x >= 0) {
                sum += x;
            }
        }

        return sum;
    });

    cout << left
         << setw(18) << "Algorithm"
         << setw(16) << "Work Units"
         << setw(16) << "Median (ms)"
         << "\n";

    cout << string(50, '-') << "\n";

    cout << left << setw(18) << "Binary Array"
         << setw(16) << workBinary
         << fixed << setprecision(3)
         << tOrderedBinary / 1000.0 << "\n";

    cout << left << setw(18) << "AVL"
         << setw(16) << workAVL
         << tOrderedAVL / 1000.0 << "\n";

    cout << left << setw(18) << "CHORD"
         << setw(16) << workCHORD
         << tOrderedCHORD / 1000.0 << "\n";

    cout << left << setw(18) << "PBI"
         << setw(16) << workPBI
         << tOrderedPBI / 1000.0 << "\n";

    cout << left << setw(18) << "KILAT v2"
         << setw(16) << workKILAT
         << tOrderedKILAT / 1000.0 << "\n";

    // ========================================================================
    // 3. DYNAMIC REPLACEMENT
    // 1024 DELETE + INSERT PAIRS
    // ========================================================================

    cout << "\n";
    cout << "============================================================\n";
    cout << "3. DYNAMIC REPLACEMENT\n";
    cout << "============================================================\n";

    const uint32_t REPLACE_COUNT = 1024;

    auto dynamicTest = [&](int algorithm) -> double {

        if (algorithm == 0) {
            vector<uint32_t> arrayData = wl.sorted;
            auto start = Clock::now();
            for (uint32_t i = 0; i < REPLACE_COUNT; ++i) {
                uint32_t oldKey = wl.keys[i];
                uint32_t newKey = wl.maxKey + 1024 + i * STRIDE;
                auto it = lower_bound(arrayData.begin(), arrayData.end(), oldKey);
                if (it != arrayData.end() && *it == oldKey) arrayData.erase(it);
                auto pos = lower_bound(arrayData.begin(), arrayData.end(), newKey);
                arrayData.insert(pos, newKey);
            }
            auto finish = Clock::now();
            g_sink += arrayData.front();
            return chrono::duration<double, micro>(finish - start).count();
        }

        if (algorithm == 1) {
            HashIndex h(wl.keys);
            auto start = Clock::now();
            for (uint32_t i = 0; i < REPLACE_COUNT; ++i) {
                h.remove(wl.keys[i]);
                h.insert(wl.maxKey + 1024 + i * STRIDE);
            }
            auto finish = Clock::now();
            g_sink += h.bytes();
            return chrono::duration<double, micro>(finish - start).count();
        }

        if (algorithm == 2) {
            DirectAddress d(wl.maxKey + 3000000);
            for (uint32_t x : wl.keys) d.insert(x);
            auto start = Clock::now();
            for (uint32_t i = 0; i < REPLACE_COUNT; ++i) {
                d.remove(wl.keys[i]);
                d.insert(wl.maxKey + 1024 + i * STRIDE);
            }
            auto finish = Clock::now();
            g_sink += d.bytes();
            return chrono::duration<double, micro>(finish - start).count();
        }

        if (algorithm == 3) {
            AVLTree a;
            for (uint32_t x : wl.keys) a.insert(x);
            auto start = Clock::now();
            for (uint32_t i = 0; i < REPLACE_COUNT; ++i) {
                a.remove(wl.keys[i]);
                a.insert(wl.maxKey + 1024 + i * STRIDE);
            }
            auto finish = Clock::now();
            g_sink += a.bytes();
            return chrono::duration<double, micro>(finish - start).count();
        }

        if (algorithm == 4) {
            CHORDIndex c;
            for (uint32_t x : wl.keys) c.insert(x);
            auto start = Clock::now();
            for (uint32_t i = 0; i < REPLACE_COUNT; ++i) {
                c.replace(wl.keys[i], wl.maxKey + 1024 + i * STRIDE);
            }
            auto finish = Clock::now();
            g_sink += c.bytes();
            return chrono::duration<double, micro>(finish - start).count();
        }

        if (algorithm == 5) {
            PBIIndex p(wl.maxKey + 3000000);
            for (uint32_t x : wl.keys) p.insert(x);
            auto start = Clock::now();
            for (uint32_t i = 0; i < REPLACE_COUNT; ++i) {
                p.remove(wl.keys[i]);
                p.insert(wl.maxKey + 1024 + i * STRIDE);
            }
            auto finish = Clock::now();
            g_sink += p.bytes();
            return chrono::duration<double, micro>(finish - start).count();
        }

        if (algorithm == 6) {
            AURAIndex u(wl.keys);
            auto start = Clock::now();
            for (uint32_t i = 0; i < REPLACE_COUNT; ++i) {
                u.remove(wl.keys[i]);
                u.insert(wl.maxKey + 1024 + i * STRIDE);
            }
            auto finish = Clock::now();
            g_sink += u.bytes();
            return chrono::duration<double, micro>(finish - start).count();
        }

        KILATv2Index k(wl.keys);
        auto start = Clock::now();
        for (uint32_t i = 0; i < REPLACE_COUNT; ++i) {
            k.remove(wl.keys[i]);
            k.insert(wl.maxKey + 1024 + i * STRIDE);
        }
        auto finish = Clock::now();
        g_sink += k.bytes();
        return chrono::duration<double, micro>(finish - start).count();
    };

    const char* dynamicNames[] = {
        "Sorted Array",
        "Hash",
        "DAT",
        "AVL",
        "CHORD",
        "PBI",
        "AURA",
        "KILAT v2*"
    };

    cout << left
         << setw(18) << "Algorithm"
         << "1024 replacements (us)\n";

    cout << string(48, '-') << "\n";

    for (int i = 0; i < 8; ++i) {

        vector<double> times;

        for (int round = 0; round < 7; ++round) {

            times.push_back(dynamicTest(i));
        }

        sort(times.begin(), times.end());

        cout << left
             << setw(18) << dynamicNames[i]
             << fixed << setprecision(2)
             << times[3] << "\n";
    }

    cout << "\n*NOTE: KILAT v2 updates Layer 1 in O(1) and marks Layer 2\n";
    cout << " (sorted/radix hint) dirty for lazy rebuild on next lowerBound().\n";

    // ========================================================================
    // 4. MEMORY ESTIMATION
    // ========================================================================

    cout << "\n";
    cout << "============================================================\n";
    cout << "4. STRUCTURE MEMORY ESTIMATION\n";
    cout << "============================================================\n";

    cout << left
         << setw(18) << "Algorithm"
         << right
         << setw(18) << "Bytes"
         << setw(14) << "KiB"
         << "\n";

    cout << string(50, '-') << "\n";

    auto memoryRow = [&](string name, size_t bytes) {

        cout << left
             << setw(18) << name
             << right
             << setw(18) << bytes
             << setw(14) << fixed << setprecision(2)
             << bytes / 1024.0
             << "\n";
    };

    memoryRow(
        "Linear Array",
        wl.keys.capacity() * sizeof(uint32_t)
    );

    memoryRow(
        "Binary Array",
        wl.sorted.capacity() * sizeof(uint32_t)
    );

    memoryRow("Hash", hash.bytes());

    memoryRow("DAT", dat.bytes());

    memoryRow("AVL", avl.bytes());

    memoryRow("CHORD", chord.bytes());

    memoryRow("PBI", pbi.bytes());

    memoryRow("AURA", aura.bytes());

    memoryRow("KILAT v2", kilat.bytes());

    cout << "\n";
    cout << "NOTE: These are structure allocation estimates.\n";
    cout << "Allocator metadata and some container overhead may be excluded.\n";

    // ========================================================================
    // 5. ACTUAL RSS MEMORY
    // ========================================================================

    cout << "\n";
    cout << "============================================================\n";
    cout << "5. ACTUAL PROCESS RSS MEMORY\n";
    cout << "============================================================\n";

    cout << "RSS delta measured in isolated child processes.\n";
    cout << "Linux /proc/self/statm is required.\n\n";

    auto rssRow = [&](string name, long long bytes) {

        cout << left << setw(18) << name;

        if (bytes < 0) {
            cout << "Unavailable\n";
        }
        else {
            cout << fixed << setprecision(2)
                 << bytes / 1024.0
                 << " KiB\n";
        }
    };

    rssRow("Linear", rssLinear);
    rssRow("Binary", rssBinary);
    rssRow("Hash", rssHash);
    rssRow("DAT", rssDAT);
    rssRow("AVL", rssAVL);
    rssRow("CHORD", rssCHORD);
    rssRow("PBI", rssPBI);
    rssRow("AURA", rssAURA);
    rssRow("KILAT v2", rssKILAT);

    // ========================================================================
    // 6. FINAL VALIDATION
    // ========================================================================

    cout << "\n";
    cout << "============================================================\n";
    cout << "6. FINAL CORRECTNESS VALIDATION\n";
    cout << "============================================================\n";

    cout << "Expected hits : "
         << wl.expectedHits << "\n";

    cout << "Linear hits   : "
         << linearResult.hits << "\n";

    cout << "Binary hits   : "
         << binaryResult.hits << "\n";

    cout << "Hash hits     : "
         << hashResult.hits << "\n";

    cout << "DAT hits      : "
         << datResult.hits << "\n";

    cout << "AVL hits      : "
         << avlResult.hits << "\n";

    cout << "CHORD hits    : "
         << chordResult.hits << "\n";

    cout << "PBI hits      : "
         << pbiResult.hits << "\n";

    cout << "AURA hits     : "
         << auraResult.hits << "\n";

    cout << "KILAT v2 hits : "
         << kilatResult.hits << "\n";

    cout << "\n";

    if (correct) {
        cout << "CORRECTNESS: PASS\n";
    }
    else {
        cout << "CORRECTNESS: FAIL\n";
    }

    cout << "\n";
    cout << "============================================================\n";
    cout << "BENCHMARK FINISHED\n";
    cout << "Sink: " << g_sink << "\n";
    cout << "============================================================\n";

    return 0;
}
