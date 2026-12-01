#ifndef IDGENERATOR_H_INCLUDED
#define IDGENERATOR_H_INCLUDED

#pragma once

#include <cstdint>
#include <structure/DynamicArray.h>

struct IDGenerator {
private:
    DynamicArray<uint64_t> words;
    uint32_t count = 0u;
    uint32_t head = 0u;

public:
    struct Iterator {
        const DynamicArray<uint64_t>& words;
        uint32_t wordIndex;
        uint32_t bitIndex;
        uint64_t currentWord;
        uint32_t maxWord;

        Iterator(const DynamicArray<uint64_t>& words, uint32_t wi, uint32_t mw) : words(words), wordIndex(wi), bitIndex(0u), currentWord(0ull), maxWord(mw) {
            advanceToNextSetBit();
        }

        uint32_t operator*() const {
            return ((wordIndex - 1u) << 6u) | bitIndex;
        }

        Iterator& operator++() {
            currentWord &= currentWord - 1ull;
            advanceToNextSetBit();
            return *this;
        }

        bool operator!=(const Iterator& other) const {
            return wordIndex != other.wordIndex || currentWord != other.currentWord;
        }

    private:
        void advanceToNextSetBit() {
            while (true) {
                if (currentWord) {
                    bitIndex = __builtin_ctzll(currentWord);
                    return;
                }
                if (wordIndex >= maxWord) {
                    return;
                }
                currentWord = words[wordIndex++];
            }
        }
    };

    IDGenerator() {
        this->words.add(0ull);
    }

    IDGenerator(const IDGenerator&) = delete;
    IDGenerator& operator=(const IDGenerator&) = delete;

    IDGenerator(IDGenerator&& other) noexcept : words(std::move(other.words)), count(other.count) {
        other.count = 0u;
    }

    IDGenerator& operator=(IDGenerator&& other) noexcept {
        if (this != &other) {
            words = std::move(other.words);
            count = other.count;
            other.count = 0u;
        }
        return *this;
    }

    uint32_t getNewID() {
        count++;
        uint32_t u = head >> 6u;
        if (u == words.size()) {
            words.add(0ull);
        }
        uint64_t word = (~words[u]) & (0xFFFFFFFFFFFFFFFFull << (head & 63u));
        while (true) {
            if (word != 0ull) {
                uint32_t off = __builtin_ctzll(word);
                words[u] |= 1ull << off;
                uint32_t ID = (u << 6u) + off;
                head = ID + 1u;
                return ID;
            }
            if (++u == words.size()) {
                words.add(0ull);
                words[u] |= 1ull;
                uint32_t ID = u << 6u;
                head = ID + 1u;
                return ID;
            }
            word = ~words[u];
        }
    }

    void getNewIDs(uint32_t amt, uint32_t* dst) {
        uint32_t idx = 0u;
        uint32_t u = head >> 6u;
        if (u == words.size()) {
            words.add(0ull);
        }
        uint64_t word = (~words[u]) & (0xFFFFFFFFFFFFFFFFull << (head & 63u));
        while (idx < amt) {
            if (word != 0ull) {
                uint32_t off = __builtin_ctzll(word);
                uint64_t mask = 1ull << off;
                words[u] |= mask;
                word &= ~mask;
                uint32_t ID = (u << 6u) + off;
                head = ID + 1u;
                dst[idx++] = ID;
                count++;
                continue;
            }
            if (++u == words.size()) {
                words.add(0ull);
                words[u] |= 1ull;
                word = 0xFFFFFFFFFFFFFFFEull;
                uint32_t ID = u << 6u;
                head = ID + 1u;
                dst[idx++] = ID;
                count++;
                continue;
            }
            word = ~words[u];
        }
    }

    void free(uint32_t ID) {
        uint32_t u = ID >> 6u;
        if (u >= words.size()) {
            return;
        }
        const uint64_t mask = 1ull << (ID & 63u);
        uint64_t& word = words[u];
        if (mask & word) {
            word ^= mask;
            head = ID < head ? ID : head;
            count--;
        }
    }

    bool valid(uint32_t ID) {
        uint32_t u = ID >> 6u;
        if (u >= words.size()) {
            return false;
        }
        const uint64_t mask = 1ull << (ID & 63u);
        uint64_t& word = words[u];
        return mask & word;
    }

    inline void clear() {
        words.clear(true);
        words.add(0ull);
        count = 0;
    }

    inline uint32_t getCount() const {
        return count;
    }

    inline DynamicArray<uint64_t>& getWords() {
        return words;
    }

    Iterator begin() const {
        return Iterator(words, 0, words.size());
    }

    Iterator end() const {
        return Iterator(words, words.size(), words.size());
    }
};

#endif
