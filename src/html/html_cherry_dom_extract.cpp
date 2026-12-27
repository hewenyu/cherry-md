#include "sentinel/html/html_cherry_dom.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "html_cherry_internal.hpp"
#include "html_scan_utils.hpp"
#include "html_topology.hpp"
#include "sentinel/upstream/auth.hpp"

namespace sentinel::html {

namespace {

struct UrlParts {
    std::string_view scheme{};
    std::string_view host{};
    std::string_view path{};
    bool has_origin{false};
};

UrlParts parse_url_parts(std::string_view url) noexcept {
    UrlParts p;
    const std::size_t sep = url.find("://");
    if (sep != std::string_view::npos && sep > 0U) {
        p.scheme = url.substr(0U, sep);
        const std::size_t auth_start = sep + 3U;
        const std::size_t path_start = url.find_first_of("/?#", auth_start);
        const std::string_view authority =
            (path_start == std::string_view::npos)
                ? url.substr(auth_start)
                : url.substr(auth_start, path_start - auth_start);
        const std::size_t colon = authority.find(':');
        p.host = (colon == std::string_view::npos) ? authority : authority.substr(0U, colon);
        p.has_origin = !p.host.empty() &&
            (detail::ascii_iequals(p.scheme, "http") || detail::ascii_iequals(p.scheme, "https"));
        if (path_start != std::string_view::npos) {
            const std::size_t path_end = url.find_first_of("?#", path_start);
            p.path = (path_end == std::string_view::npos)
                ? url.substr(path_start)
                : url.substr(path_start, path_end - path_start);
        }
    } else {
        const std::size_t path_end = url.find_first_of("?#");
        p.path = (path_end == std::string_view::npos) ? url : url.substr(0U, path_end);
    }
    return p;
}

bool host_is_or_subdomain(std::string_view host, std::string_view domain) noexcept {
    if (detail::ascii_iequals(host, domain)) {
        return true;
    }
    return host.size() > domain.size() + 1U &&
           host[host.size() - domain.size() - 1U] == '.' &&
           detail::ascii_iequals(host.substr(host.size() - domain.size()), domain);
}

bool path_has_forbidden_segment(std::string_view path) noexcept {
    static constexpr std::array<std::string_view, 14> kBlockedSegments{
        "admin", "wp-admin", "login", "signin", "sign-in", "logout",
        "register", "signup", "sign-up", "privacy", "privacy-policy",
        "terms", "terms-of-service", "tos",
    };
    std::size_t i = 0U;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') ++i;
        const std::size_t start = i;
        while (i < path.size() && path[i] != '/') ++i;
        if (i > start) {
            std::string_view seg = path.substr(start, i - start);
            const std::size_t dot = seg.find('.');
            if (dot != std::string_view::npos) {
                const std::string_view ext = seg.substr(dot);
                if (detail::ascii_iequals(ext, ".apk")) {
                    return true;
                }
                seg = seg.substr(0U, dot);
            }
            for (const auto blk : kBlockedSegments) {
                if (detail::ascii_iequals(seg, blk)) {
                    return true;
                }
            }
        }
    }
    return false;
}

std::string_view strip_url_fragment(std::string_view url) noexcept {
    const std::size_t hash = url.find('#');
    return (hash == std::string_view::npos) ? url : url.substr(0U, hash);
}

bool is_rejected_navigation_link(
    const HtmlLink& lnk,
    const UrlParts& base_parts,
    std::string_view base_no_frag,
    std::string_view src_no_frag) noexcept {
    if (lnk.resolved_url.empty() || lnk.has_ad_hint) {
        return true;
    }
    const std::string_view url = lnk.resolved_url;
    if (url.front() == '#') {
        return true;
    }
    const std::string_view no_frag = strip_url_fragment(url);
    if ((!base_no_frag.empty() && no_frag == base_no_frag) ||
        (!src_no_frag.empty() && no_frag == src_no_frag)) {
        return true;
    }

    const UrlParts parts = parse_url_parts(url);
    if (!parts.scheme.empty() && !parts.has_origin) {
        return true;
    }
    if (parts.path.size() >= 4U &&
        detail::ascii_iequals(parts.path.substr(parts.path.size() - 4U), ".apk")) {
        return true;
    }
    if (path_has_forbidden_segment(parts.path)) {
        return true;
    }

    static constexpr std::array<std::string_view, 5> kBlockedLegalDomains{
        "beian.miit.gov.cn", "miit.gov.cn", "beian.gov.cn", "12377.cn", "cyberpolice.cn",
    };
    if (parts.has_origin) {
        const bool same_host =
            base_parts.has_origin && detail::ascii_iequals(base_parts.host, parts.host);
        if (!same_host) {
            for (const auto dom : kBlockedLegalDomains) {
                if (host_is_or_subdomain(parts.host, dom)) {
                    return true;
                }
            }
        }
    }
    return false;
}

int score_nav_candidate(
    const HtmlLink& lnk,
    bool has_w3c_rel,
    bool has_cue,
    bool base_has_origin) noexcept {
    if (!has_w3c_rel && !has_cue) {
        return 0;
    }
    if (lnk.from_head_link_tag && has_w3c_rel) {
        return (!base_has_origin || lnk.same_origin) ? 600 : 500;
    }
    if (has_w3c_rel) {
        return (!base_has_origin || lnk.same_origin) ? 450 : 350;
    }
    if (base_has_origin && !lnk.same_origin) {
        return 0;
    }
    return lnk.in_nav_or_aside ? 200 : 250;
}

}

HtmlNavigation extract_validated_navigation(const CherryDomDocument& doc) {
    HtmlNavigation nav;
    const UrlParts base_parts = parse_url_parts(doc.effective_base_url);
    const std::string_view base_no_frag = strip_url_fragment(doc.effective_base_url);
    const std::string_view src_no_frag = strip_url_fragment(doc.source_url);

    int best_prev = 0;
    int best_next = 0;
    int best_toc = 0;

    for (const auto& lnk : doc.links) {
        if (is_rejected_navigation_link(lnk, base_parts, base_no_frag, src_no_frag)) {
            continue;
        }
        const int sp = score_nav_candidate(lnk, lnk.has_rel_prev, lnk.is_prev_cue, base_parts.has_origin);
        if (sp > best_prev) {
            best_prev = sp;
            nav.prev_url = lnk.resolved_url;
        }
        const int sn = score_nav_candidate(lnk, lnk.has_rel_next, lnk.is_next_cue, base_parts.has_origin);
        if (sn > best_next) {
            best_next = sn;
            nav.next_url = lnk.resolved_url;
        }
        const int st = score_nav_candidate(lnk, lnk.has_rel_toc, lnk.is_toc_cue, base_parts.has_origin);
        if (st > best_toc) {
            best_toc = st;
            nav.toc_url = lnk.resolved_url;
        }
    }
    return nav;
}

std::string extract_cherry_main_html(
    const CherryDomDocument& doc,
    std::span<const std::uint8_t> keep_mask,
    std::size_t skip_title_item_idx) {
    std::string out;
    out.reserve(4096U);
    out.append("<article class=\"sentinel-main\">\n");

    struct OpenContainer {
        CherryContainerKind kind{CherryContainerKind::ul};
        std::uint32_t node_id{0U};
        std::uint32_t sub_slot_id{0U};
        std::uint32_t start{1U};
        bool has_open_sub_slot{false};
    };
    std::vector<OpenContainer> open_frames;

    auto same_container = [](const OpenContainer& open, const CherryContainerFrame& target) noexcept {
        if (open.kind != target.kind) return false;
        if (open.node_id != 0U && target.node_id != 0U) return open.node_id == target.node_id;
        return open.kind != CherryContainerKind::ol || open.start == target.start;
    };

    auto close_sub_slot = [&](OpenContainer& frame) {
        if (!frame.has_open_sub_slot) return;
        if (frame.kind == CherryContainerKind::ul || frame.kind == CherryContainerKind::ol) {
            out.append("</li>\n");
        } else if (frame.kind == CherryContainerKind::dl) {
            out.append("</dd>\n");
        }
        frame.has_open_sub_slot = false;
        frame.sub_slot_id = 0U;
    };

    auto close_frames_to = [&](std::size_t target_depth) {
        while (open_frames.size() > target_depth) {
            close_sub_slot(open_frames.back());
            switch (open_frames.back().kind) {
                case CherryContainerKind::ul: out.append("</ul>\n"); break;
                case CherryContainerKind::ol: out.append("</ol>\n"); break;
                case CherryContainerKind::dl: out.append("</dl>\n"); break;
                case CherryContainerKind::details: out.append("</details>\n"); break;
                case CherryContainerKind::blockquote: out.append("</blockquote>\n"); break;
                case CherryContainerKind::figure: out.append("</figure>\n"); break;
            }
            open_frames.pop_back();
        }
    };

    auto open_parent_sub_slot_if_needed = [&](const CherryContainerFrame& parent_target) {
        if (open_frames.empty() || open_frames.back().has_open_sub_slot) return;
        auto& top = open_frames.back();
        if (top.kind == CherryContainerKind::ul || top.kind == CherryContainerKind::ol) {
            out.append("<li>");
            top.has_open_sub_slot = true;
            top.sub_slot_id = parent_target.sub_slot_id;
        } else if (top.kind == CherryContainerKind::dl && parent_target.sub_slot_id != 0U) {
            out.append("<dd>\n");
            top.has_open_sub_slot = true;
            top.sub_slot_id = parent_target.sub_slot_id;
        }
    };

    auto append_block_html = [&](
        const CherryCandidateItem& item,
        bool inside_blockquote,
        bool inside_figure) {
        const std::string idx_str = std::to_string(item.item_index);
        switch (item.kind) {
            case CherryItemKind::heading: {
                const std::uint8_t lvl =
                    (item.heading_level >= 1U && item.heading_level <= 6U)
                        ? item.heading_level
                        : 2U;
                out.append("<h");
                out.push_back(static_cast<char>('0' + lvl));
                out.append(" data-sentinel-block=\"");
                out.append(idx_str);
                out.append("\">");
                out.append(item.clean_inner_html);
                out.append("</h");
                out.push_back(static_cast<char>('0' + lvl));
                out.append(">\n");
                break;
            }
            case CherryItemKind::prose:
            case CherryItemKind::list_item:
                out.append("<p data-sentinel-block=\"");
                out.append(idx_str);
                out.append("\">");
                out.append(item.clean_inner_html);
                out.append("</p>\n");
                break;
            case CherryItemKind::blockquote:
                if (inside_blockquote) {
                    out.append("<p data-sentinel-block=\"");
                    out.append(idx_str);
                    out.append("\">");
                    out.append(item.clean_inner_html);
                    out.append("</p>\n");
                } else {
                    out.append("<blockquote data-sentinel-block=\"");
                    out.append(idx_str);
                    out.append("\">");
                    out.append(item.clean_inner_html);
                    out.append("</blockquote>\n");
                }
                break;
            case CherryItemKind::code_block:
                out.append("<pre data-sentinel-block=\"");
                out.append(idx_str);
                out.append("\"><code");
                if (!item.code_language.empty()) {
                    out.append(" class=\"language-");
                    out.append(detail::escape_html_attr(item.code_language));
                    out.push_back('"');
                }
                out.push_back('>');
                out.append(item.clean_inner_html);
                out.append("</code></pre>\n");
                break;
            case CherryItemKind::data_table:
                out.append("<table data-sentinel-block=\"");
                out.append(idx_str);
                out.append("\">");
                out.append(item.clean_inner_html);
                out.append("</table>\n");
                break;
            case CherryItemKind::figure_or_image:
                if (inside_figure) {
                    out.append("<p data-sentinel-block=\"");
                    out.append(idx_str);
                    out.append("\">");
                    out.append(item.clean_inner_html);
                    out.append("</p>\n");
                } else {
                    out.append("<figure data-sentinel-block=\"");
                    out.append(idx_str);
                    out.append("\">");
                    out.append(item.clean_inner_html);
                    out.append("</figure>\n");
                }
                break;
            case CherryItemKind::demo_block:
                out.append("<div class=\"sentinel-demo\" data-sentinel-block=\"");
                out.append(idx_str);
                out.append("\">");
                out.append(item.clean_inner_html);
                out.append("</div>\n");
                break;
            case CherryItemKind::math_block:
                out.append("<div data-sentinel-math=\"display\" data-sentinel-block=\"");
                out.append(idx_str);
                out.append("\">");
                out.append(item.clean_inner_html);
                out.append("</div>\n");
                break;
            case CherryItemKind::horizontal_rule:
                out.append("<hr data-sentinel-block=\"");
                out.append(idx_str);
                out.append("\">\n");
                break;
        }
    };

    const std::size_t n = std::min(doc.items.size(), keep_mask.size());
    for (std::size_t i = 0U; i < n; ++i) {
        if (keep_mask[i] == 0U || i == skip_title_item_idx) {
            continue;
        }
        const auto& item = doc.items[i];

        std::vector<CherryContainerFrame> target = item.container_stack;
        if (target.empty() && !item.list_stack.empty()) {
            for (const auto& lvl : item.list_stack) {
                target.push_back(CherryContainerFrame{
                    lvl.ordered ? CherryContainerKind::ol : CherryContainerKind::ul,
                    lvl.list_node_id, lvl.li_node_id, lvl.start, lvl.ordinal});
            }
        } else if (target.empty() && item.kind == CherryItemKind::list_item) {
            target.push_back(CherryContainerFrame{CherryContainerKind::ul, 0U, 0U, 1U, 1U});
        }

        std::size_t common = 0U;
        while (common < open_frames.size() && common < target.size()) {
            if (!same_container(open_frames[common], target[common])) break;
            const auto& of = open_frames[common];
            const auto& tf = target[common];
            ++common;
            if (of.kind == CherryContainerKind::ul || of.kind == CherryContainerKind::ol ||
                of.kind == CherryContainerKind::dl) {
                const bool same_sub =
                    (!of.has_open_sub_slot && tf.sub_slot_id == 0U) ||
                    (of.has_open_sub_slot && of.sub_slot_id != 0U && of.sub_slot_id == tf.sub_slot_id);
                if (!same_sub) break;
            }
        }

        close_frames_to(common);

        if (common > 0U && open_frames.back().has_open_sub_slot) {
            const auto& tf = target[common - 1U];
            const bool same_sub =
                (open_frames.back().sub_slot_id != 0U &&
                 open_frames.back().sub_slot_id == tf.sub_slot_id);
            if (!same_sub) {
                close_sub_slot(open_frames.back());
            }
        }

        while (open_frames.size() < target.size()) {
            const std::size_t d = open_frames.size();
            if (d > 0U) {
                open_parent_sub_slot_if_needed(target[d - 1U]);
            }
            const auto& fr = target[d];
            switch (fr.kind) {
                case CherryContainerKind::ul:
                    out.append("<ul>\n");
                    break;
                case CherryContainerKind::ol: {
                    const std::uint32_t open_start = (fr.ordinal > 0U) ? fr.ordinal : fr.start;
                    if (open_start != 1U) {
                        out.append("<ol start=\"");
                        out.append(std::to_string(open_start));
                        out.append("\">\n");
                    } else {
                        out.append("<ol>\n");
                    }
                    break;
                }
                case CherryContainerKind::dl:
                    out.append("<dl>\n");
                    break;
                case CherryContainerKind::details:
                    out.append("<details>\n");
                    break;
                case CherryContainerKind::blockquote:
                    out.append("<blockquote>\n");
                    break;
                case CherryContainerKind::figure:
                    out.append("<figure>\n");
                    break;
            }
            open_frames.push_back(OpenContainer{fr.kind, fr.node_id, 0U, fr.start, false});
        }

        bool inside_blockquote = false;
        bool inside_figure = false;
        for (const auto& of : open_frames) {
            if (of.kind == CherryContainerKind::blockquote) inside_blockquote = true;
            if (of.kind == CherryContainerKind::figure) inside_figure = true;
        }

        if (!open_frames.empty() && open_frames.back().kind == CherryContainerKind::details &&
            item.semantic_tag == "summary") {
            out.append("<summary data-sentinel-block=\"");
            out.append(std::to_string(item.item_index));
            out.append("\">");
            out.append(item.clean_inner_html);
            out.append("</summary>\n");
            continue;
        }
        if (!open_frames.empty() && open_frames.back().kind == CherryContainerKind::figure &&
            item.semantic_tag == "figcaption") {
            out.append("<figcaption data-sentinel-block=\"");
            out.append(std::to_string(item.item_index));
            out.append("\">");
            out.append(item.clean_inner_html);
            out.append("</figcaption>\n");
            continue;
        }
        if (!open_frames.empty() && open_frames.back().kind == CherryContainerKind::dl &&
            item.semantic_tag == "dt") {
            close_sub_slot(open_frames.back());
            out.append("<dt data-sentinel-block=\"");
            out.append(std::to_string(item.item_index));
            out.append("\">");
            out.append(item.clean_inner_html);
            out.append("</dt>\n");
            continue;
        }
        if (!open_frames.empty() && open_frames.back().kind == CherryContainerKind::dl &&
            target.back().sub_slot_id != 0U) {
            auto& top = open_frames.back();
            if (!top.has_open_sub_slot) {
                top.has_open_sub_slot = true;
                top.sub_slot_id = target.back().sub_slot_id;
                if (item.kind == CherryItemKind::prose) {
                    out.append("<dd data-sentinel-block=\"");
                    out.append(std::to_string(item.item_index));
                    out.append("\">");
                    out.append(item.clean_inner_html);
                    continue;
                }
                out.append("<dd>\n");
            }
            append_block_html(item, inside_blockquote, inside_figure);
            continue;
        }
        if (!open_frames.empty() &&
            (open_frames.back().kind == CherryContainerKind::ul ||
             open_frames.back().kind == CherryContainerKind::ol)) {
            auto& top = open_frames.back();
            if (top.has_open_sub_slot) {
                append_block_html(item, inside_blockquote, inside_figure);
            } else if (item.kind == CherryItemKind::list_item) {
                out.append("<li data-sentinel-block=\"");
                out.append(std::to_string(item.item_index));
                out.append("\">");
                out.append(item.clean_inner_html);
                top.has_open_sub_slot = true;
                top.sub_slot_id = target.back().sub_slot_id;
            } else {
                out.append("<li>");
                append_block_html(item, inside_blockquote, inside_figure);
                top.has_open_sub_slot = true;
                top.sub_slot_id = target.back().sub_slot_id;
            }
            continue;
        }

        append_block_html(item, inside_blockquote, inside_figure);
    }

    close_frames_to(0U);
    out.append("</article>");
    return out;
}

namespace detail {

namespace {

std::uint16_t compute_lca_jump_cherry(
    const std::vector<std::uint32_t>& a,
    const std::vector<std::uint32_t>& b) noexcept {
    const std::size_t lim = std::min(a.size(), b.size());
    std::size_t lca = 0U;
    while (lca < lim && a[lca] == b[lca]) ++lca;
    const std::size_t dist = (a.size() - lca) + (b.size() - lca);
    return static_cast<std::uint16_t>(std::min<std::size_t>(dist, 65535U));
}

}

void finalize_cherry_dom_topology(
    CherryDomDocument& doc,
    const std::vector<std::vector<std::uint32_t>>& item_ancestor_paths) {
    const std::size_t n = doc.items.size();
    std::unordered_map<std::uint32_t, std::uint32_t> parent_counts;
    parent_counts.reserve(n);
    for (const auto& item : doc.items) ++parent_counts[item.parent_node_id];
    for (std::size_t i = 0U; i < n; ++i) {
        auto& item = doc.items[i];
        const auto it = parent_counts.find(item.parent_node_id);
        item.parent_child_item_count = (it != parent_counts.end()) ? it->second : 1U;
        if (i < item_ancestor_paths.size()) {
            const auto& path = item_ancestor_paths[i];
            if (path.size() <= 64U) {
                item.ancestor_node_ids = path;
            } else {
                item.ancestor_node_ids.clear();
                item.ancestor_node_ids.reserve(64U);
                item.ancestor_node_ids.insert(
                    item.ancestor_node_ids.end(), path.begin(), path.begin() + 16);
                item.ancestor_node_ids.insert(
                    item.ancestor_node_ids.end(), path.end() - 48, path.end());
            }
        }
        if (i > 0U) {
            const bool same_p = (item.parent_node_id == doc.items[i - 1U].parent_node_id);
            item.same_parent_prev = same_p;
            doc.items[i - 1U].same_parent_next = same_p;
            if (i < item_ancestor_paths.size()) {
                const std::uint16_t jump =
                    compute_lca_jump_cherry(item_ancestor_paths[i - 1U], item_ancestor_paths[i]);
                item.lca_jump_prev = jump;
                doc.items[i - 1U].lca_jump_next = jump;
            }
        }
    }

    const std::uint32_t max_idx = (n > 0U) ? static_cast<std::uint32_t>(n - 1U) : 0U;
    for (auto& lnk : doc.links) {
        if (n == 0U) lnk.anchor_block_index = 0U;
        else if (lnk.anchor_block_index > max_idx) lnk.anchor_block_index = max_idx;
        lnk.same_origin = urls_have_same_origin(doc.effective_base_url, lnk.resolved_url);
        parse_w3c_rel_tokens(lnk.rel, lnk.has_rel_prev, lnk.has_rel_next, lnk.has_rel_toc);
    }
    for (auto& img : doc.images) {
        if (n == 0U) img.anchor_block_index = 0U;
        else if (img.anchor_block_index > max_idx) img.anchor_block_index = max_idx;
    }
}

}

}
