/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   IntrusiveList.hpp
 *
 * Multi-tag O(1) doubly-linked intrusive list with zero dynamic allocation. Objects may
 * belong to multiple lists simultaneously via distinct tag bases. Not internally
 * synchronized; callers must guard concurrent mutations.
 */

#pragma once

#include <cstddef>

namespace gbx::foundation
{

struct DefaultListTag
{
};

/// @brief Intrusive doubly-linked list hook parameterized by `Tag` for multi-list membership.
template <typename Tag = DefaultListTag> class IntrusiveListNode
{
public:
    constexpr IntrusiveListNode() noexcept = default;
    IntrusiveListNode(const IntrusiveListNode&) = delete;
    IntrusiveListNode& operator=(const IntrusiveListNode&) = delete;

    [[nodiscard]] bool is_linked() const noexcept { return next_ != nullptr || prev_ != nullptr; }

private:
    template <typename T, typename ListTag> friend class IntrusiveList;

    IntrusiveListNode* prev_{nullptr};
    IntrusiveListNode* next_{nullptr};
};

/// @brief Multi-tag O(1) doubly-linked intrusive list (zero dynamic allocation).
template <typename T, typename Tag = DefaultListTag> class IntrusiveList
{
public:
    using Node = IntrusiveListNode<Tag>;

    class Iterator
    {
    public:
        explicit Iterator(Node* node) noexcept
            : node_(node)
        {
        }
        T& operator*() const noexcept { return *static_cast<T*>(node_); }
        T* operator->() const noexcept { return static_cast<T*>(node_); }
        Iterator& operator++() noexcept
        {
            node_ = node_->next_;
            return *this;
        }
        bool operator==(const Iterator& other) const noexcept { return node_ == other.node_; }
        bool operator!=(const Iterator& other) const noexcept { return node_ != other.node_; }

    private:
        Node* node_;
    };

    constexpr IntrusiveList() noexcept = default;
    IntrusiveList(const IntrusiveList&) = delete;
    IntrusiveList& operator=(const IntrusiveList&) = delete;

    [[nodiscard]] bool empty() const noexcept { return head_ == nullptr; }
    [[nodiscard]] std::size_t size() const noexcept { return count_; }

    [[nodiscard]] T* front() noexcept { return static_cast<T*>(head_); }
    [[nodiscard]] const T* front() const noexcept { return static_cast<const T*>(head_); }
    [[nodiscard]] T* back() noexcept { return static_cast<T*>(tail_); }
    [[nodiscard]] const T* back() const noexcept { return static_cast<const T*>(tail_); }

    void push_front(T& item) noexcept
    {
        Node* node = static_cast<Node*>(&item);
        node->prev_ = nullptr;
        node->next_ = head_;
        if (head_ != nullptr)
        {
            head_->prev_ = node;
        }
        else
        {
            tail_ = node;
        }
        head_ = node;
        ++count_;
    }

    void push_back(T& item) noexcept
    {
        Node* node = static_cast<Node*>(&item);
        node->next_ = nullptr;
        node->prev_ = tail_;
        if (tail_ != nullptr)
        {
            tail_->next_ = node;
        }
        else
        {
            head_ = node;
        }
        tail_ = node;
        ++count_;
    }

    [[nodiscard]] T* pop_front() noexcept
    {
        if (head_ == nullptr)
        {
            return nullptr;
        }
        Node* node = head_;
        remove(*static_cast<T*>(node));
        return static_cast<T*>(node);
    }

    void remove(T& item) noexcept
    {
        Node* node = static_cast<Node*>(&item);
        if (node->prev_ != nullptr)
        {
            node->prev_->next_ = node->next_;
        }
        else if (head_ == node)
        {
            head_ = node->next_;
        }
        if (node->next_ != nullptr)
        {
            node->next_->prev_ = node->prev_;
        }
        else if (tail_ == node)
        {
            tail_ = node->prev_;
        }
        node->prev_ = nullptr;
        node->next_ = nullptr;
        if (count_ > 0)
        {
            --count_;
        }
    }

    void clear() noexcept
    {
        Node* cur = head_;
        while (cur != nullptr)
        {
            Node* next = cur->next_;
            cur->prev_ = nullptr;
            cur->next_ = nullptr;
            cur = next;
        }
        head_ = nullptr;
        tail_ = nullptr;
        count_ = 0;
    }

    [[nodiscard]] Iterator begin() noexcept { return Iterator{head_}; }
    [[nodiscard]] Iterator end() noexcept { return Iterator{nullptr}; }

private:
    Node* head_{nullptr};
    Node* tail_{nullptr};
    std::size_t count_{0};
};

} // namespace gbx::foundation
