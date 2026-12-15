#include <std/algorithm>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <memory>
#include <random>
#include <vector>

namespace {
    constexpr bool sorts_at_compile_time() {
        int values[] { 4, 1, 3, 2, 1 };
        kstd::sort(values, values + 5);
        if (values[0] != 1 || values[1] != 1 || values[4] != 4) {
            return false;
        }
        kstd::sort(values + 1, values + 4, [](int a, int b) { return a > b; });
        return values[0] == 1 && values[1] == 3 && values[2] == 2
            && values[3] == 1 && values[4] == 4;
    }

    static_assert(sorts_at_compile_time());

    std::vector<std::size_t> test_sizes() {
        std::vector<std::size_t> sizes;
        for (std::size_t n = 0; n <= 128; n++) {
            sizes.push_back(n);
        }
        for (std::size_t n : { 256, 512, 1024, 4096 }) {
            sizes.push_back(n - 1);
            sizes.push_back(n);
            sizes.push_back(n + 1);
        }
        return sizes;
    }

    int test_key(std::size_t index, std::size_t count, int pattern, std::mt19937& random) {
        switch (pattern) {
            case 0: return static_cast<int>(random() % 31) - 15;
            case 1: return static_cast<int>(index);
            case 2: return static_cast<int>(count - index);
            case 3: return 7;
            default: return static_cast<int>(index % 2);
        }
    }

    std::size_t test_ranges(const std::vector<std::size_t>& sizes) {
        std::mt19937 random(20261125);
        std::size_t cases = 0;
        for (auto count : sizes) {
            for (int pattern = 0; pattern < 5; pattern++) {
                std::vector<int> input;
                for (std::size_t i = 0; i < count; i++) {
                    input.push_back(test_key(i, count, pattern, random));
                }

                auto actual = input;
                auto expected = input;
                kstd::sort(actual.begin(), actual.end());
                std::sort(expected.begin(), expected.end());
                assert(actual == expected);
                cases++;

                for (bool descending : { false, true }) {
                    actual = input;
                    expected = input;
                    auto compare = [descending](int a, int b) {
                        return descending ? a > b : a < b;
                    };
                    std::size_t comparisons = 0;
                    kstd::sort(actual.begin(), actual.end(), [&](int a, int b) {
                        comparisons++;
                        return compare(a, b);
                    });
                    std::sort(expected.begin(), expected.end(), compare);
                    assert(actual == expected);

                    std::size_t levels = 0;
                    for (std::size_t run = 1; run < count; run *= 2) {
                        levels++;
                    }
                    assert(comparisons <= 4 * count * levels);
                    cases++;
                }
            }
        }

        int* empty = nullptr;
        kstd::sort(empty, empty);
        int values[] { 99, 3, 1, 2, -99 };
        kstd::sort(values + 1, values + 4);
        assert(values[0] == 99 && values[1] == 1 && values[2] == 2
            && values[3] == 3 && values[4] == -99);

        std::array<std::unique_ptr<int>, 4> move_only {
            std::make_unique<int>(4), std::make_unique<int>(1),
            std::make_unique<int>(3), std::make_unique<int>(2)
        };
        kstd::sort(move_only.begin(), move_only.end(), [](const auto& a, const auto& b) {
            return *a < *b;
        });
        for (std::size_t i = 0; i < move_only.size(); i++) {
            assert(*move_only[i] == static_cast<int>(i + 1));
        }
        return cases;
    }

    struct Item {
        int key {};
        kstd::SingleNode hook {};
        kstd::SingleNode secondary_hook {};

        Item() = default;
        Item(const Item&) = delete;
        Item& operator=(const Item&) = delete;
        Item(Item&&) = delete;
        Item& operator=(Item&&) = delete;

        bool operator<(const Item& other) const {
            return key < other.key;
        }
    };

    using Deque = kstd::SingleDeque<Item, &Item::hook>;
    using SecondaryDeque = kstd::SingleDeque<Item, &Item::secondary_hook>;

    template<typename Queue>
    void check_order(Queue& queue, const std::vector<Item*>& expected) {
        std::size_t index = 0;
        for (auto& item : queue) {
            assert(index < expected.size());
            assert(&item == expected[index++]);
        }
        assert(index == expected.size());
        assert(queue.size() == expected.size());
        assert(queue.empty() == expected.empty());
    }

    std::size_t test_deques(const std::vector<std::size_t>& sizes) {
        std::mt19937 random(20261125);
        std::size_t cases = 0;
        for (auto count : sizes) {
            for (int pattern = 0; pattern < 5; pattern++) {
                std::array<Item, 4097> items;
                Deque queue;
                SecondaryDeque secondary;
                std::vector<Item*> expected;
                for (std::size_t i = 0; i < count; i++) {
                    items[i].key = test_key(i, count, pattern, random);
                    queue.push_tail(&items[i]);
                    secondary.push_tail(&items[i]);
                    expected.push_back(&items[i]);
                }
                const auto secondary_expected = expected;

                kstd::sort(queue);
                std::stable_sort(expected.begin(), expected.end(), [](const Item* a, const Item* b) {
                    return *a < *b;
                });
                check_order(queue, expected);
                cases++;

                for (bool descending : { true, false }) {
                    std::size_t comparisons = 0;
                    kstd::sort(queue, [descending, &comparisons](const Item& a, const Item& b) {
                        comparisons++;
                        return descending ? a.key > b.key : a.key < b.key;
                    });
                    std::stable_sort(expected.begin(), expected.end(),
                        [descending](const Item* a, const Item* b) {
                            return descending ? a->key > b->key : a->key < b->key;
                        });
                    check_order(queue, expected);
                    check_order(secondary, secondary_expected);
                    if (count < 2) {
                        assert(comparisons == 0);
                    }
                    cases++;
                }

                Item extra;
                queue.push_tail(&extra);
                expected.push_back(&extra);
                check_order(queue, expected);
                assert(queue.pop_tail() == &extra);
                expected.pop_back();
                check_order(queue, expected);
                if (!expected.empty()) {
                    assert(queue.pop_tail() == expected.back());
                    expected.pop_back();
                    check_order(queue, expected);
                }
                if (!expected.empty()) {
                    Item* first = queue.pop_head();
                    assert(first == expected.front());
                    expected.erase(expected.begin());
                    check_order(queue, expected);
                    queue.push_head(first);
                    expected.insert(expected.begin(), first);
                    check_order(queue, expected);
                    Item* middle = expected[expected.size() / 2];
                    queue.remove(middle);
                    expected.erase(expected.begin() + expected.size() / 2);
                    check_order(queue, expected);
                }
                for (Item* item : expected) {
                    assert(queue.pop_head() == item);
                }
                assert(queue.empty());
                assert(queue.pop_head() == nullptr);
                assert(queue.pop_tail() == nullptr);
                queue.push_tail(&extra);
                assert(queue.pop_head() == &extra);
                assert(queue.empty());
                check_order(secondary, secondary_expected);
            }
        }
        return cases;
    }
}

int main() {
    const auto sizes = test_sizes();
    const auto ranges = test_ranges(sizes);
    const auto deques = test_deques(sizes);
    std::printf("Passed %zu range sort cases and %zu intrusive deque sort cases.\n", ranges, deques);
}
