#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <string>
#include <vector>

using namespace std;
using Clock = chrono::high_resolution_clock;

// ==========================================
// 1. DIRECT ADDRESS TABLE (DAT)
// ==========================================
struct DAT {
    vector<uint8_t> table;
    DAT(size_t universe) : table(universe + 1, 0) {}
    void insert(int key) { table[key] = 1; }
    void remove(int key) { table[key] = 0; }
    bool search(int key, uint64_t& work) const {
        work++;
        return key >= 0 && (size_t)key < table.size() && table[key] == 1;
    }
};

// ==========================================
// 2. HASH TABLE (OPEN ADDRESSING - LINEAR PROBING)
// ==========================================
struct HashTable {
    vector<int> keys;
    vector<uint8_t> state; // 0: empty, 1: occupied, 2: tombstone
    size_t cap;
    bool bad_hash;

    HashTable(size_t capacity, bool adversarial = false)
        : keys(capacity, -1), state(capacity, 0), cap(capacity), bad_hash(adversarial) {}

    size_t hash_fn(int key) const {
        if (bad_hash) return 0; // Constant hash untuk stress test collision
        uint32_t x = static_cast<uint32_t>(key);
        x = ((x >> 16) ^ x) * 0x45d9f3b;
        x = ((x >> 16) ^ x) * 0x45d9f3b;
        x = (x >> 16) ^ x;
        return x % cap;
    }

    void insert(int key) {
        size_t idx = hash_fn(key);
        size_t first_tomb = cap;
        for (size_t i = 0; i < cap; ++i) {
            size_t pos = (idx + i) % cap;
            if (state[pos] == 0) {
                size_t target = (first_tomb != cap) ? first_tomb : pos;
                keys[target] = key;
                state[target] = 1;
                return;
            }
            if (state[pos] == 2 && first_tomb == cap) first_tomb = pos;
            if (state[pos] == 1 && keys[pos] == key) return;
        }
    }

    void remove(int key) {
        size_t idx = hash_fn(key);
        for (size_t i = 0; i < cap; ++i) {
            size_t pos = (idx + i) % cap;
            if (state[pos] == 0) return;
            if (state[pos] == 1 && keys[pos] == key) {
                state[pos] = 2;
                return;
            }
        }
    }

    bool search(int key, uint64_t& work) const {
        size_t idx = hash_fn(key);
        for (size_t i = 0; i < cap; ++i) {
            work++;
            size_t pos = (idx + i) % cap;
            if (state[pos] == 0) return false;
            if (state[pos] == 1 && keys[pos] == key) return true;
        }
        return false;
    }

    size_t memory_bytes() const { return cap * sizeof(int) + cap * sizeof(uint8_t); }
};

// ==========================================
// 3. ORDINARY BST & AVL TREE
// ==========================================
struct Node {
    int key;
    int height;
    Node *left, *right;
    Node(int k) : key(k), height(1), left(nullptr), right(nullptr) {}
};

int get_h(Node* n) { return n ? n->height : 0; }
int get_bal(Node* n) { return n ? get_h(n->left) - get_h(n->right) : 0; }

Node* rotate_right(Node* y) {
    Node* x = y->left;
    Node* T2 = x->right;
    x->right = y;
    y->left = T2;
    y->height = max(get_h(y->left), get_h(y->right)) + 1;
    x->height = max(get_h(x->left), get_h(x->right)) + 1;
    return x;
}

Node* rotate_left(Node* x) {
    Node* y = x->right;
    Node* T2 = y->left;
    y->left = x;
    x->right = T2;
    x->height = max(get_h(x->left), get_h(x->right)) + 1;
    y->height = max(get_h(y->left), get_h(y->right)) + 1;
    return y;
}

Node* insert_bst(Node* root, int key) {
    if (!root) return new Node(key);
    if (key < root->key) root->left = insert_bst(root->left, key);
    else if (key > root->key) root->right = insert_bst(root->right, key);
    root->height = max(get_h(root->left), get_h(root->right)) + 1;
    return root;
}

Node* insert_avl(Node* node, int key) {
    if (!node) return new Node(key);
    if (key < node->key) node->left = insert_avl(node->left, key);
    else if (key > node->key) node->right = insert_avl(node->right, key);
    else return node;

    node->height = 1 + max(get_h(node->left), get_h(node->right));
    int bal = get_bal(node);

    if (bal > 1 && key < node->left->key) return rotate_right(node);
    if (bal < -1 && key > node->right->key) return rotate_left(node);
    if (bal > 1 && key > node->left->key) {
        node->left = rotate_left(node->left);
        return rotate_right(node);
    }
    if (bal < -1 && key < node->right->key) {
        node->right = rotate_right(node->right);
        return rotate_left(node);
    }
    return node;
}

Node* min_node(Node* n) {
    while (n->left) n = n->left;
    return n;
}

Node* delete_avl(Node* root, int key) {
    if (!root) return root;
    if (key < root->key) root->left = delete_avl(root->left, key);
    else if (key > root->key) root->right = delete_avl(root->right, key);
    else {
        if (!root->left || !root->right) {
            Node* temp = root->left ? root->left : root->right;
            delete root;
            return temp;
        }
        Node* temp = min_node(root->right);
        root->key = temp->key;
        root->right = delete_avl(root->right, temp->key);
    }
    root->height = 1 + max(get_h(root->left), get_h(root->right));
    int bal = get_bal(root);

    if (bal > 1 && get_bal(root->left) >= 0) return rotate_right(root);
    if (bal > 1 && get_bal(root->left) < 0) {
        root->left = rotate_left(root->left);
        return rotate_right(root);
    }
    if (bal < -1 && get_bal(root->right) <= 0) return rotate_left(root);
    if (bal < -1 && get_bal(root->right) > 0) {
        root->right = rotate_right(root->right);
        return rotate_left(root);
    }
    return root;
}

bool search_tree(Node* root, int key, uint64_t& work) {
    Node* cur = root;
    while (cur) {
        work++;
        if (key == cur->key) return true;
        cur = (key < cur->key) ? cur->left : cur->right;
    }
    return false;
}

void free_tree(Node* root) {
    if (!root) return;
    free_tree(root->left);
    free_tree(root->right);
    delete root;
}

// ==========================================
// 4. TRIE UNTUK ALPHANUMERIC SKU
// ==========================================
struct TrieNode {
    TrieNode* children[36]; // A-Z (0..25), 0-9 (26..35)
    bool is_end;
    TrieNode() : is_end(false) { fill(begin(children), end(children), nullptr); }
};

class Trie {
    TrieNode* root;
    size_t node_count;

    int char_idx(char c) const {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= '0' && c <= '9') return 26 + (c - '0');
        return -1;
    }

    void collect(TrieNode* n, size_t& count) const {
        if (!n) return;
        if (n->is_end) count++;
        for (int i = 0; i < 36; ++i)
            if (n->children[i]) collect(n->children[i], count);
    }

public:
    Trie() : root(new TrieNode()), node_count(1) {}

    void insert(const string& sku) {
        TrieNode* cur = root;
        for (char c : sku) {
            int idx = char_idx(c);
            if (idx < 0) continue;
            if (!cur->children[idx]) {
                cur->children[idx] = new TrieNode();
                node_count++;
            }
            cur = cur->children[idx];
        }
        cur->is_end = true;
    }

    size_t count_prefix(const string& prefix) const {
        TrieNode* cur = root;
        for (char c : prefix) {
            int idx = char_idx(c);
            if (idx < 0 || !cur->children[idx]) return 0;
            cur = cur->children[idx];
        }
        size_t matches = 0;
        collect(cur, matches);
        return matches;
    }

    size_t memory_bytes() const { return node_count * sizeof(TrieNode); }
};

// ==========================================
// HELPER BENCHMARK & DATA GENERATOR
// ==========================================
vector<int> generate_even_keys(size_t n, uint32_t seed) {
    vector<int> keys(n);
    for (size_t i = 0; i < n; ++i) keys[i] = static_cast<int>((i + 1) * 2);
    mt19937 rng(seed);
    shuffle(keys.begin(), keys.end(), rng);
    return keys;
}

vector<int> generate_queries(const vector<int>& existing, size_t q_count, double hit_rate, uint32_t seed) {
    mt19937 rng(seed);
    uniform_int_distribution<size_t> dist(0, existing.size() - 1);
    vector<int> queries(q_count);
    size_t hits = static_cast<size_t>(q_count * hit_rate);
    for (size_t i = 0; i < q_count; ++i) {
        int base = existing[dist(rng)];
        queries[i] = (i < hits) ? base : (base + 1); // Genap = Hit, Ganjil = Miss
    }
    shuffle(queries.begin(), queries.end(), rng);
    return queries;
}

template <typename Func>
double measure_median_us(Func fn, int batches = 7) {
    vector<double> times;
    for (int b = 0; b < batches; ++b) {
        auto t0 = Clock::now();
        fn();
        auto t1 = Clock::now();
        times.push_back(chrono::duration<double, micro>(t1 - t0).count());
    }
    sort(times.begin(), times.end());
    return times[batches / 2];
}

// ==========================================
// SKENARIO DEMO
// ==========================================
void demo_exact_match() {
    const size_t N = 16384;
    const size_t Q = 2048;
    auto keys = generate_even_keys(N, 20261207);
    auto queries = generate_queries(keys, Q, 0.75, 901);

    vector<int> sorted_arr = keys;
    sort(sorted_arr.begin(), sorted_arr.end());

    DAT dat(N * 2 + 10);
    HashTable ht(32768, false);
    Node* avl = nullptr;
    for (int k : keys) {
        dat.insert(k);
        ht.insert(k);
        avl = insert_avl(avl, k);
    }

    uint64_t w_lin = 0, w_bin = 0, w_avl = 0, w_hash = 0, w_dat = 0;
    size_t hits_check = 0;

    for (int q : queries) {
        // Linear
        for (int k : keys) { w_lin++; if (k == q) break; }
        // Binary
        int l = 0, r = (int)N - 1;
        while (l <= r) {
            w_bin++;
            int m = l + (r - l) / 2;
            if (sorted_arr[m] == q) break;
            if (sorted_arr[m] < q) l = m + 1;
            else r = m - 1;
        }
        // AVL, Hash, DAT
        search_tree(avl, q, w_avl);
        bool h1 = ht.search(q, w_hash);
        bool h2 = dat.search(q, w_dat);
        assert(h1 == h2 && h1 == (q % 2 == 0));
        if (h2) hits_check++;
    }

    double t_bin = measure_median_us([&]() {
        uint64_t dummy = 0;
        for (int q : queries) {
            int l = 0, r = (int)N - 1;
            while (l <= r) {
                int m = l + (r - l) / 2;
                if (sorted_arr[m] == q) { dummy++; break; }
                if (sorted_arr[m] < q) l = m + 1; else r = m - 1;
            }
        }
    });

    double t_hash = measure_median_us([&]() {
        uint64_t dummy = 0;
        for (int q : queries) ht.search(q, dummy);
    });

    double t_dat = measure_median_us([&]() {
        uint64_t dummy = 0;
        for (int q : queries) dat.search(q, dummy);
    });

    cout << "\n=== DEMO 1: EXACT-MATCH SEARCH (N=16,384 | Q=2,048 | Verified Hits=" << hits_check << ") ===\n";
    cout << left << setw(16) << "Structure" << setw(16) << "Primary Work" << "Median Time (us)\n";
    cout << string(48, '-') << "\n";
    cout << setw(16) << "Linear Search" << setw(16) << w_lin << "N/A (Baseline)\n";
    cout << setw(16) << "Binary Search" << setw(16) << w_bin << fixed << setprecision(2) << t_bin << "\n";
    cout << setw(16) << "AVL Tree"      << setw(16) << w_avl << "-\n";
    cout << setw(16) << "Hash Table"    << setw(16) << w_hash << t_hash << "\n";
    cout << setw(16) << "DAT"           << setw(16) << w_dat << t_dat << "\n";

    free_tree(avl);
}

void demo_dynamic_and_bst_stress() {
    const size_t N = 4096;
    Node* bst = nullptr;
    Node* avl = nullptr;

    for (size_t i = 1; i <= N; ++i) {
        int k = static_cast<int>(i * 2);
        bst = insert_bst(bst, k);
        avl = insert_avl(avl, k);
    }

    uint64_t w_bst = 0, w_avl = 0;
    for (size_t i = 1; i <= N; ++i) {
        int q = static_cast<int>(i * 2);
        search_tree(bst, q, w_bst);
        search_tree(avl, q, w_avl);
    }

    cout << "\n=== DEMO 2A: SORTED INSERTION STRESS TEST (4,096 Keys) ===\n";
    cout << "Ordinary BST -> Levels: " << get_h(bst) << " | Total Node Visits: " << w_bst << "\n";
    cout << "AVL Tree     -> Levels: " << get_h(avl) << " | Total Node Visits: " << w_avl << "\n";

    // Dynamic 1,024 replacement pairs
    auto keys = generate_even_keys(16384, 20261207);
    Node* dyn_avl = nullptr;
    HashTable dyn_ht(32768);
    for (int k : keys) { dyn_avl = insert_avl(dyn_avl, k); dyn_ht.insert(k); }

    double t_arr = measure_median_us([&]() {
        vector<int> arr = keys;
        sort(arr.begin(), arr.end());
        for (int i = 0; i < 1024; ++i) {
            int old_k = keys[i], new_k = 100000 + i * 2;
            auto it = lower_bound(arr.begin(), arr.end(), old_k);
            if (it != arr.end()) arr.erase(it);
            arr.insert(lower_bound(arr.begin(), arr.end(), new_k), new_k);
        }
    }, 3);

    double t_avl_dyn = measure_median_us([&]() {
        for (int i = 0; i < 1024; ++i) {
            int old_k = keys[i], new_k = 100000 + i * 2;
            dyn_avl = delete_avl(dyn_avl, old_k);
            dyn_avl = insert_avl(dyn_avl, new_k);
            // Kembalikan state untuk batch berikutnya
            dyn_avl = delete_avl(dyn_avl, new_k);
            dyn_avl = insert_avl(dyn_avl, old_k);
        }
    }, 5) / 2.0;

    cout << "\n=== DEMO 2B: DYNAMIC REPLACEMENT (1,024 Delete/Insert Pairs) ===\n";
    cout << "Sorted Array Median : " << fixed << setprecision(2) << t_arr << " us\n";
    cout << "AVL Tree Median     : " << fixed << setprecision(2) << t_avl_dyn << " us\n";

    free_tree(bst);
    free_tree(avl);
    free_tree(dyn_avl);
}

void demo_weaknesses_and_trie() {
    auto keys = generate_even_keys(3072, 20261207);
    auto queries = generate_queries(keys, 2048, 0.75, 901);

    HashTable normal_ht(8192, false); // 37.5% load
    HashTable const_ht(8192, true);   // Adversarial constant hash
    for (int k : keys) {
        normal_ht.insert(k);
        const_ht.insert(k);
    }

    uint64_t p_norm = 0, p_const = 0;
    for (int q : queries) {
        normal_ht.search(q, p_norm);
        const_ht.search(q, p_const);
    }

    cout << "\n=== DEMO 3A: HASH COLLISION STRESS (n=3,072 | Load=37.5%) ===\n";
    cout << "Normal Hash Probes   : " << p_norm << " | Index Bytes: " << normal_ht.memory_bytes() << "\n";
    cout << "Constant Hash Probes : " << p_const << " | Index Bytes: " << const_ht.memory_bytes() << "\n";

    // Trie Alphanumeric SKU Test
    Trie trie;
    mt19937 rng(20261207);
    const string prefixes[] = {"A0", "B0", "C0"};
    for (int i = 0; i < 16384; ++i) {
        string sku = prefixes[i % 3] + to_string(100000 + (rng() % 900000));
        trie.insert(sku);
    }
    size_t matched = trie.count_prefix("A0");
    cout << "\n=== DEMO 3B: TRIE ALPHANUMERIC SKU PREFIX ===\n";
    cout << "Prefix 'A0' Matches  : " << matched << " items\n";
    cout << "Trie Dense Allocation: " << trie.memory_bytes() << " bytes\n";
}

int main() {
    int choice = -1;
    while (choice != 0) {
        cout << "\n=============================================\n";
        cout << " WAREHOUSE INVENTORY DSA BENCHMARK (C++17)\n";
        cout << "=============================================\n";
        cout << "1. Demo 1: Exact-Match Search (Slide 14)\n";
        cout << "2. Demo 2: Dynamic & BST Stress Test (Slide 15)\n";
        cout << "3. Demo 3: Hash Collision & Trie Prefix (Slide 16)\n";
        cout << "4. Run All Demos\n";
        cout << "0. Exit\n";
        cout << "Select option: ";
        if (!(cin >> choice)) break;

        if (choice == 1) demo_exact_match();
        else if (choice == 2) demo_dynamic_and_bst_stress();
        else if (choice == 3) demo_weaknesses_and_trie();
        else if (choice == 4) {
            demo_exact_match();
            demo_dynamic_and_bst_stress();
            demo_weaknesses_and_trie();
        }
    }
    return 0;
}
