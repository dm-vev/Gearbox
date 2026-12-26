/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   IntrusiveRedBlackTree.hpp
 *
 * O(log N) intrusive Red-Black Tree for ordered regions, caches, and timer queues.
 * Zero dynamic allocation; supports multiple simultaneous trees via distinct tags.
 * Not internally synchronized; callers must guard concurrent mutations.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

namespace gbx::foundation {

struct DefaultTreeTag {};

/// @brief Intrusive Red-Black Tree hook parameterized by `Tag` for multi-tree membership.
template <typename Tag = DefaultTreeTag>
class IntrusiveRedBlackNode {
 public:
  enum class Color : std::uint8_t { Red = 0, Black = 1 };

  constexpr IntrusiveRedBlackNode() noexcept = default;
  IntrusiveRedBlackNode(const IntrusiveRedBlackNode&) = delete;
  IntrusiveRedBlackNode& operator=(const IntrusiveRedBlackNode&) = delete;

  [[nodiscard]] bool is_linked() const noexcept { return linked_; }

 private:
  template <typename T, typename KeyExtractor, typename TreeTag>
  friend class IntrusiveRedBlackTree;

  IntrusiveRedBlackNode* parent_{nullptr};
  IntrusiveRedBlackNode* left_{nullptr};
  IntrusiveRedBlackNode* right_{nullptr};
  Color color_{Color::Black};
  bool linked_{false};
};

/// @brief O(log N) intrusive Red-Black Tree with zero dynamic allocation.
template <typename T, typename KeyExtractor, typename Tag = DefaultTreeTag>
class IntrusiveRedBlackTree {
 public:
  using Node = IntrusiveRedBlackNode<Tag>;
  using KeyType = decltype(KeyExtractor::key(std::declval<const T&>()));

  constexpr IntrusiveRedBlackTree() noexcept = default;
  IntrusiveRedBlackTree(const IntrusiveRedBlackTree&) = delete;
  IntrusiveRedBlackTree& operator=(const IntrusiveRedBlackTree&) = delete;

  [[nodiscard]] bool empty() const noexcept { return root_ == nullptr; }
  [[nodiscard]] std::size_t size() const noexcept { return count_; }

  [[nodiscard]] T* find(const KeyType& key) const noexcept {
    Node* cur = root_;
    while (cur != nullptr) {
      const auto& cur_key = KeyExtractor::key(*static_cast<const T*>(cur));
      if (key < cur_key) {
        cur = cur->left_;
      } else if (cur_key < key) {
        cur = cur->right_;
      } else {
        return static_cast<T*>(cur);
      }
    }
    return nullptr;
  }

  [[nodiscard]] T* lower_bound(const KeyType& key) const noexcept {
    Node* cur = root_;
    Node* candidate = nullptr;
    while (cur != nullptr) {
      const auto& cur_key = KeyExtractor::key(*static_cast<const T*>(cur));
      if (!(cur_key < key)) {
        candidate = cur;
        cur = cur->left_;
      } else {
        cur = cur->right_;
      }
    }
    return static_cast<T*>(candidate);
  }

  [[nodiscard]] T* first() const noexcept {
    Node* cur = root_;
    if (cur == nullptr) {
      return nullptr;
    }
    while (cur->left_ != nullptr) {
      cur = cur->left_;
    }
    return static_cast<T*>(cur);
  }

  [[nodiscard]] static T* next(T* item) noexcept {
    if (item == nullptr) {
      return nullptr;
    }
    Node* node = static_cast<Node*>(item);
    if (node->right_ != nullptr) {
      Node* cur = node->right_;
      while (cur->left_ != nullptr) {
        cur = cur->left_;
      }
      return static_cast<T*>(cur);
    }
    Node* parent = node->parent_;
    while (parent != nullptr && node == parent->right_) {
      node = parent;
      parent = parent->parent_;
    }
    return static_cast<T*>(parent);
  }

  /// @brief Inserts `item` by extracted key; returns false if a duplicate key exists.
  bool insert(T& item) noexcept {
    Node* z = static_cast<Node*>(&item);
    const auto& key = KeyExtractor::key(item);

    Node* y = nullptr;
    Node* x = root_;
    while (x != nullptr) {
      y = x;
      const auto& x_key = KeyExtractor::key(*static_cast<const T*>(x));
      if (key < x_key) {
        x = x->left_;
      } else if (x_key < key) {
        x = x->right_;
      } else {
        return false;
      }
    }

    z->parent_ = y;
    z->left_ = nullptr;
    z->right_ = nullptr;
    z->color_ = Node::Color::Red;
    z->linked_ = true;

    if (y == nullptr) {
      root_ = z;
    } else if (key < KeyExtractor::key(*static_cast<const T*>(y))) {
      y->left_ = z;
    } else {
      y->right_ = z;
    }

    ++count_;
    fix_insert(z);
    return true;
  }

  /// @brief Unlinks `item` if currently linked and rebalances the tree.
  void remove(T& item) noexcept {
    Node* z = static_cast<Node*>(&item);
    if (!z->linked_) {
      return;
    }

    Node* y = z;
    Node* x = nullptr;
    Node* x_parent = nullptr;
    auto y_orig_color = y->color_;

    if (z->left_ == nullptr) {
      x = z->right_;
      x_parent = z->parent_;
      transplant(z, z->right_);
    } else if (z->right_ == nullptr) {
      x = z->left_;
      x_parent = z->parent_;
      transplant(z, z->left_);
    } else {
      y = subtree_min(z->right_);
      y_orig_color = y->color_;
      x = y->right_;
      if (y->parent_ == z) {
        x_parent = y;
      } else {
        x_parent = y->parent_;
        transplant(y, y->right_);
        y->right_ = z->right_;
        y->right_->parent_ = y;
      }
      transplant(z, y);
      y->left_ = z->left_;
      y->left_->parent_ = y;
      y->color_ = z->color_;
    }

    z->parent_ = nullptr;
    z->left_ = nullptr;
    z->right_ = nullptr;
    z->color_ = Node::Color::Black;
    z->linked_ = false;
    --count_;

    if (y_orig_color == Node::Color::Black) {
      fix_erase(x, x_parent);
    }
  }

 private:
  static bool is_red(Node* n) noexcept { return n != nullptr && n->color_ == Node::Color::Red; }

  static Node* subtree_min(Node* n) noexcept {
    while (n->left_ != nullptr) {
      n = n->left_;
    }
    return n;
  }

  void rotate_left(Node* x) noexcept {
    Node* y = x->right_;
    x->right_ = y->left_;
    if (y->left_ != nullptr) {
      y->left_->parent_ = x;
    }
    y->parent_ = x->parent_;
    if (x->parent_ == nullptr) {
      root_ = y;
    } else if (x == x->parent_->left_) {
      x->parent_->left_ = y;
    } else {
      x->parent_->right_ = y;
    }
    y->left_ = x;
    x->parent_ = y;
  }

  void rotate_right(Node* x) noexcept {
    Node* y = x->left_;
    x->left_ = y->right_;
    if (y->right_ != nullptr) {
      y->right_->parent_ = x;
    }
    y->parent_ = x->parent_;
    if (x->parent_ == nullptr) {
      root_ = y;
    } else if (x == x->parent_->right_) {
      x->parent_->right_ = y;
    } else {
      x->parent_->left_ = y;
    }
    y->right_ = x;
    x->parent_ = y;
  }

  void transplant(Node* u, Node* v) noexcept {
    if (u->parent_ == nullptr) {
      root_ = v;
    } else if (u == u->parent_->left_) {
      u->parent_->left_ = v;
    } else {
      u->parent_->right_ = v;
    }
    if (v != nullptr) {
      v->parent_ = u->parent_;
    }
  }

  void fix_insert(Node* z) noexcept {
    while (z != root_ && is_red(z->parent_)) {
      Node* gp = z->parent_->parent_;
      if (z->parent_ == gp->left_) {
        Node* uncle = gp->right_;
        if (is_red(uncle)) {
          z->parent_->color_ = Node::Color::Black;
          uncle->color_ = Node::Color::Black;
          gp->color_ = Node::Color::Red;
          z = gp;
        } else {
          if (z == z->parent_->right_) {
            z = z->parent_;
            rotate_left(z);
          }
          z->parent_->color_ = Node::Color::Black;
          gp->color_ = Node::Color::Red;
          rotate_right(gp);
        }
      } else {
        Node* uncle = gp->left_;
        if (is_red(uncle)) {
          z->parent_->color_ = Node::Color::Black;
          uncle->color_ = Node::Color::Black;
          gp->color_ = Node::Color::Red;
          z = gp;
        } else {
          if (z == z->parent_->left_) {
            z = z->parent_;
            rotate_right(z);
          }
          z->parent_->color_ = Node::Color::Black;
          gp->color_ = Node::Color::Red;
          rotate_left(gp);
        }
      }
    }
    if (root_ != nullptr) {
      root_->color_ = Node::Color::Black;
    }
  }

  void fix_erase(Node* x, Node* parent) noexcept {
    while (x != root_ && !is_red(x)) {
      if (parent == nullptr) {
        break;
      }
      if (x == parent->left_) {
        Node* w = parent->right_;
        if (is_red(w)) {
          w->color_ = Node::Color::Black;
          parent->color_ = Node::Color::Red;
          rotate_left(parent);
          w = parent->right_;
        }
        if (w == nullptr || (!is_red(w->left_) && !is_red(w->right_))) {
          if (w != nullptr) {
            w->color_ = Node::Color::Red;
          }
          x = parent;
          parent = x->parent_;
        } else {
          if (!is_red(w->right_)) {
            if (w->left_ != nullptr) {
              w->left_->color_ = Node::Color::Black;
            }
            w->color_ = Node::Color::Red;
            rotate_right(w);
            w = parent->right_;
          }
          w->color_ = parent->color_;
          parent->color_ = Node::Color::Black;
          if (w->right_ != nullptr) {
            w->right_->color_ = Node::Color::Black;
          }
          rotate_left(parent);
          x = root_;
        }
      } else {
        Node* w = parent->left_;
        if (is_red(w)) {
          w->color_ = Node::Color::Black;
          parent->color_ = Node::Color::Red;
          rotate_right(parent);
          w = parent->left_;
        }
        if (w == nullptr || (!is_red(w->right_) && !is_red(w->left_))) {
          if (w != nullptr) {
            w->color_ = Node::Color::Red;
          }
          x = parent;
          parent = x->parent_;
        } else {
          if (!is_red(w->left_)) {
            if (w->right_ != nullptr) {
              w->right_->color_ = Node::Color::Black;
            }
            w->color_ = Node::Color::Red;
            rotate_left(w);
            w = parent->left_;
          }
          w->color_ = parent->color_;
          parent->color_ = Node::Color::Black;
          if (w->left_ != nullptr) {
            w->left_->color_ = Node::Color::Black;
          }
          rotate_right(parent);
          x = root_;
        }
      }
    }
    if (x != nullptr) {
      x->color_ = Node::Color::Black;
    }
  }

  Node* root_{nullptr};
  std::size_t count_{0};
};

}  // namespace gbx::foundation
