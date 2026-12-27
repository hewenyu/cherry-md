#include "html_topology.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "html_scan_utils.hpp"

namespace sentinel::html::detail {

namespace {

struct OriginSlice {
    std::string_view scheme{};
    std::string_view authority{};
    bool valid{false};
};

OriginSlice extract_origin(std::string_view url) noexcept {
    OriginSlice out;
    const std::size_t sep = url.find("://");
    if (sep == std::string_view::npos || sep == 0U) {
        return out;
    }
    const std::string_view scheme = url.substr(0U, sep);
    if (!ascii_iequals(scheme, "http") && !ascii_iequals(scheme, "https")) {
        return out;
    }
    const std::size_t auth_start = sep + 3U;
    std::size_t auth_end = url.find_first_of("/?#", auth_start);
    if (auth_end == std::string_view::npos) {
        auth_end = url.size();
    }
    if (auth_end <= auth_start) {
        return out;
    }
    out.scheme = scheme;
    out.authority = url.substr(auth_start, auth_end - auth_start);
    out.valid = true;
    return out;
}

std::uint16_t compute_lca_jump(
    const std::vector<std::uint32_t>& a,
    const std::vector<std::uint32_t>& b) noexcept {
    const std::size_t lim = std::min(a.size(), b.size());
    std::size_t lca = 0U;
    while (lca < lim && a[lca] == b[lca]) {
        ++lca;
    }
    const std::size_t dist = (a.size() - lca) + (b.size() - lca);
    return static_cast<std::uint16_t>(std::min<std::size_t>(dist, 65535U));
}

}

bool parse_start_tag_attrs(std::string_view attr_blob, ParsedAttrs* out) noexcept {
    bool self_closing = false;
    std::size_t i = 0U;
    while (i < attr_blob.size()) {
        while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
        if (i >= attr_blob.size()) break;
        if (attr_blob[i] == '/') {
            ++i;
            if (i == attr_blob.size()) {
                self_closing = true;
                break;
            }
            continue;
        }
        const std::size_t kstart = i;
        while (i < attr_blob.size() && attr_blob[i] != '=' && attr_blob[i] != '/' &&
               std::isspace(static_cast<unsigned char>(attr_blob[i])) == 0) {
            ++i;
        }
        const std::string_view key = attr_blob.substr(kstart, i - kstart);
        if (key.empty()) {
            ++i;
            continue;
        }
        while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
        std::string_view val{};
        if (i < attr_blob.size() && attr_blob[i] == '=') {
            ++i;
            while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) != 0) ++i;
            if (i < attr_blob.size() && (attr_blob[i] == '"' || attr_blob[i] == '\'')) {
                const char quote = attr_blob[i++];
                const std::size_t vstart = i;
                while (i < attr_blob.size() && attr_blob[i] != quote) ++i;
                val = attr_blob.substr(vstart, i - vstart);
                if (i < attr_blob.size()) ++i;
            } else {
                const std::size_t vstart = i;
                while (i < attr_blob.size() && std::isspace(static_cast<unsigned char>(attr_blob[i])) == 0) ++i;
                val = attr_blob.substr(vstart, i - vstart);
            }
        }
        if (out != nullptr) {
            if (ascii_iequals(key, "name")) out->name = val;
            else if (ascii_iequals(key, "property")) out->property = val;
            else if (ascii_iequals(key, "content")) out->content = val;
            else if (ascii_iequals(key, "rel")) out->rel = val;
            else if (ascii_iequals(key, "href")) out->href = val;
            else if (ascii_iequals(key, "datetime")) out->datetime = val;
            else if (ascii_iequals(key, "type")) out->type = val;
            else if (ascii_iequals(key, "class")) out->cls = val;
            else if (ascii_iequals(key, "id")) out->id = val;
            else if (ascii_iequals(key, "role")) out->role = val;
            else if (ascii_iequals(key, "aria-label")) out->aria_label = val;
            else if (ascii_iequals(key, "title")) out->title_attr = val;
            else if (ascii_iequals(key, "itemprop")) out->itemprop = val;
            else if (ascii_iequals(key, "src")) out->src = val;
            else if (ascii_iequals(key, "srcset")) out->srcset = val;
            else if (ascii_iequals(key, "alt")) out->alt = val;
            else if (ascii_iequals(key, "width")) out->width = val;
            else if (ascii_iequals(key, "height")) out->height = val;
            else if (ascii_iequals(key, "data-lang")) out->data_lang = val;
            else if (ascii_iequals(key, "data-language")) out->data_language = val;
            else if (ascii_iequals(key, "data-original")) out->data_original = val;
            else if (ascii_iequals(key, "data-lazy-src")) out->data_lazy_src = val;
            else if (ascii_iequals(key, "data-src")) out->data_src = val;
            else if (ascii_iequals(key, "data-actualsrc")) out->data_actualsrc = val;
            else if (ascii_iequals(key, "data-echo")) out->data_echo = val;
            else if (ascii_iequals(key, "data-url")) out->data_url = val;
            else if (ascii_iequals(key, "data-lazyload")) out->data_lazyload = val;
            else if (ascii_iequals(key, "data-srcset")) out->data_srcset = val;
            else if (ascii_iequals(key, "encoding")) out->encoding = val;
        }
    }
    return self_closing;
}

ParsedStartTag parse_start_tag(std::string_view raw_inner, ParsedAttrs* attrs_out) noexcept {
    ParsedStartTag out;
    std::size_t name_end = 0U;
    while (name_end < raw_inner.size() &&
           std::isspace(static_cast<unsigned char>(raw_inner[name_end])) == 0 &&
           raw_inner[name_end] != '/') {
        ++name_end;
    }
    out.raw_name = raw_inner.substr(0U, name_end);
    if (name_end < raw_inner.size()) {
        out.self_closing = parse_start_tag_attrs(raw_inner.substr(name_end), attrs_out);
    }
    return out;
}

void compute_extra_lexical_stats(
    std::string_view text,
    std::size_t& digit_count,
    std::size_t& uppercase_count,
    std::size_t& newline_count) noexcept {
    digit_count = 0U;
    uppercase_count = 0U;
    newline_count = 0U;
    for (const unsigned char ch : text) {
        if (ch >= '0' && ch <= '9') {
            ++digit_count;
        } else if (ch >= 'A' && ch <= 'Z') {
            ++uppercase_count;
        } else if (ch == '\n') {
            ++newline_count;
        }
    }
}

void parse_w3c_rel_tokens(
    std::string_view rel,
    bool& has_rel_prev,
    bool& has_rel_next,
    bool& has_rel_toc) noexcept {
    has_rel_prev = false;
    has_rel_next = false;
    has_rel_toc = false;
    std::size_t i = 0U;
    while (i < rel.size()) {
        while (i < rel.size() && std::isspace(static_cast<unsigned char>(rel[i])) != 0) {
            ++i;
        }
        const std::size_t start = i;
        while (i < rel.size() && std::isspace(static_cast<unsigned char>(rel[i])) == 0) {
            ++i;
        }
        if (i <= start) {
            continue;
        }
        const std::string_view tok = rel.substr(start, i - start);
        if (ascii_iequals(tok, "prev") || ascii_iequals(tok, "previous")) {
            has_rel_prev = true;
        } else if (ascii_iequals(tok, "next")) {
            has_rel_next = true;
        } else if (ascii_iequals(tok, "contents") || ascii_iequals(tok, "index") ||
                   ascii_iequals(tok, "up") || ascii_iequals(tok, "toc")) {
            has_rel_toc = true;
        }
    }
}

bool urls_have_same_origin(
    std::string_view base_url,
    std::string_view target_url) noexcept {
    const OriginSlice a = extract_origin(base_url);
    const OriginSlice b = extract_origin(target_url);
    if (!a.valid || !b.valid) {
        return false;
    }
    return ascii_iequals(a.authority, b.authority);
}

void finalize_dom_topology(
    ParsedHtmlDocument& doc,
    const std::vector<std::vector<std::uint32_t>>& block_ancestor_paths) {
    const std::size_t n = doc.blocks.size();
    std::unordered_map<std::uint32_t, std::uint32_t> parent_counts;
    parent_counts.reserve(n);
    for (const auto& blk : doc.blocks) {
        ++parent_counts[blk.parent_node_id];
    }
    for (std::size_t i = 0U; i < n; ++i) {
        auto& blk = doc.blocks[i];
        const auto it = parent_counts.find(blk.parent_node_id);
        blk.parent_child_block_count = (it != parent_counts.end()) ? it->second : 1U;
        if (i < block_ancestor_paths.size()) {
            const auto& path = block_ancestor_paths[i];
            if (path.size() <= 64U) {
                blk.ancestor_node_ids = path;
            } else {
                blk.ancestor_node_ids.clear();
                blk.ancestor_node_ids.reserve(64U);
                blk.ancestor_node_ids.insert(
                    blk.ancestor_node_ids.end(), path.begin(), path.begin() + 16);
                blk.ancestor_node_ids.insert(
                    blk.ancestor_node_ids.end(), path.end() - 48, path.end());
            }
        }
        if (i > 0U) {
            const bool same_p = (blk.parent_node_id == doc.blocks[i - 1U].parent_node_id);
            blk.same_parent_prev = same_p;
            doc.blocks[i - 1U].same_parent_next = same_p;
            if (i < block_ancestor_paths.size()) {
                const std::uint16_t jump =
                    compute_lca_jump(block_ancestor_paths[i - 1U], block_ancestor_paths[i]);
                blk.lca_jump_prev = jump;
                doc.blocks[i - 1U].lca_jump_next = jump;
            }
        }
    }

    const std::uint32_t max_blk_idx = (n > 0U) ? static_cast<std::uint32_t>(n - 1U) : 0U;
    for (auto& lnk : doc.links) {
        if (n == 0U) {
            lnk.anchor_block_index = 0U;
        } else if (lnk.anchor_block_index > max_blk_idx) {
            lnk.anchor_block_index = max_blk_idx;
        }
        lnk.same_origin = urls_have_same_origin(doc.effective_base_url, lnk.resolved_url);
        parse_w3c_rel_tokens(lnk.rel, lnk.has_rel_prev, lnk.has_rel_next, lnk.has_rel_toc);
    }
    for (auto& img : doc.images) {
        if (n == 0U) {
            img.anchor_block_index = 0U;
        } else if (img.anchor_block_index > max_blk_idx) {
            img.anchor_block_index = max_blk_idx;
        }
    }
}

}
