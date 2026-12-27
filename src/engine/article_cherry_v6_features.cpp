#include "sentinel/article/article_cherry_v6_features.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "sentinel/html/html_features.hpp"
#include "sentinel/micro_ml/runtime.hpp"

namespace sentinel::article {

namespace {

std::uint64_t fnv1a_prefixed(std::string_view prefix, std::string_view s) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    for (const unsigned char ch : prefix) { h ^= ch; h *= 1099511628211ULL; }
    for (const unsigned char ch : s) { h ^= ch; h *= 1099511628211ULL; }
    return h;
}

std::uint64_t mix64(std::uint64_t x) noexcept {
    x ^= x >> 30U; x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27U; x *= 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

bool is_cjk_cp(std::uint32_t cp) noexcept {
    return (cp >= 0x4E00U && cp <= 0x9FFFU) || (cp >= 0x3400U && cp <= 0x4DBFU) ||
           (cp >= 0x3040U && cp <= 0x30FFU) || (cp >= 0xAC00U && cp <= 0xD7AFU);
}

std::uint32_t decode_utf8(std::string_view s, std::size_t& i) noexcept {
    const auto b0 = static_cast<unsigned char>(s[i]);
    if ((b0 & 0x80U) == 0U) { ++i; return b0; }
    if ((b0 & 0xE0U) == 0xC0U && i + 1U < s.size()) {
        const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x1FU) << 6U) |
            static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 1U]) & 0x3FU);
        i += 2U; return cp;
    }
    if ((b0 & 0xF0U) == 0xE0U && i + 2U < s.size()) {
        const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x0FU) << 12U) |
            (static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 1U]) & 0x3FU) << 6U) |
            static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 2U]) & 0x3FU);
        i += 3U; return cp;
    }
    if ((b0 & 0xF8U) == 0xF0U && i + 3U < s.size()) {
        const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x07U) << 18U) |
            (static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 1U]) & 0x3FU) << 12U) |
            (static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 2U]) & 0x3FU) << 6U) |
            static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 3U]) & 0x3FU);
        i += 4U; return cp;
    }
    ++i; return b0;
}

std::size_t count_text_units(std::string_view text) {
    std::size_t cnt = 0U;
    bool in_word = false;
    for (std::size_t i = 0U; i < text.size();) {
        const std::uint32_t cp = decode_utf8(text, i);
        if (cp < 0x80U) {
            if (std::isalnum(static_cast<int>(cp)) != 0) {
                if (!in_word) { ++cnt; in_word = true; }
            } else {
                in_word = false;
            }
        } else {
            in_word = false;
            if (is_cjk_cp(cp)) ++cnt;
        }
    }
    return cnt;
}

struct ItemLexicalInfo {
    float token_mass{1.0F};
    float entropy{0.0F};
    float eff_info_mass{0.0F};
    std::vector<std::uint64_t> bigrams{};
    std::array<std::uint64_t, 4> submod_sig{0ULL, 0ULL, 0ULL, 0ULL};
};

ItemLexicalInfo analyze_item_lexical(const html::CherryCandidateItem& item) {
    ItemLexicalInfo out;
    const std::string_view src_text = !item.plain_text.empty()
        ? std::string_view(item.plain_text)
        : std::string_view(item.caption);

    std::vector<std::uint32_t> cps;
    cps.reserve(std::min<std::size_t>(src_text.size(), 512U));
    std::vector<std::uint64_t> units;
    units.reserve(64U);
    std::string word;
    word.reserve(32U);
    auto flush_word = [&]() {
        if (!word.empty()) {
            units.push_back(fnv1a_prefixed("w:", word));
            word.clear();
        }
    };
    for (std::size_t i = 0U; i < src_text.size();) {
        const std::size_t prev = i;
        const std::uint32_t cp = decode_utf8(src_text, i);
        cps.push_back(cp);
        if (cp < 0x80U) {
            if (std::isalnum(static_cast<int>(cp)) != 0) {
                if (word.size() < 32U) word.push_back(static_cast<char>(std::tolower(static_cast<int>(cp))));
            } else {
                flush_word();
            }
        } else {
            flush_word();
            if (is_cjk_cp(cp)) units.push_back(micro_ml::fnv1a_64(src_text.substr(prev, i - prev)));
        }
    }
    flush_word();

    const float text_tok_mass = static_cast<float>(std::max<std::size_t>(1U, units.size()));
    float text_entropy = 0.0F;
    if (cps.size() > 1U) {
        std::sort(cps.begin(), cps.end());
        const double inv_n = 1.0 / static_cast<double>(cps.size());
        double h_bits = 0.0;
        for (std::size_t j = 0U; j < cps.size();) {
            std::size_t k = j + 1U;
            while (k < cps.size() && cps[k] == cps[j]) ++k;
            const double p = static_cast<double>(k - j) * inv_n;
            h_bits -= p * std::log2(p);
            j = k;
        }
        text_entropy = static_cast<float>(std::clamp(h_bits / 6.0, 0.0, 1.0));
    }

    const bool is_visual_kind = (item.kind == html::CherryItemKind::figure_or_image ||
                                 item.kind == html::CherryItemKind::demo_block);
    if (is_visual_kind) {
        float max_area_proxy = 0.0F;
        bool has_large_or_resp = false;
        for (const auto& img : item.images) {
            if (img.is_tracker_or_placeholder || img.has_ad_hint) continue;
            if (img.width > 0U && img.height > 0U) {
                max_area_proxy = std::max(
                    max_area_proxy, static_cast<float>(img.width) * static_cast<float>(img.height));
                if (img.width >= 150U || img.height >= 120U) has_large_or_resp = true;
            } else if (img.width > 0U) {
                const float wf = static_cast<float>(img.width);
                max_area_proxy = std::max(max_area_proxy, wf * wf * 0.6F);
                if (img.width >= 150U) has_large_or_resp = true;
            } else {
                max_area_proxy = std::max(max_area_proxy, 320.0F * 200.0F);
                has_large_or_resp = true;
            }
        }
        if (item.images.empty() && item.kind == html::CherryItemKind::demo_block && !item.is_ad_or_tracker_media) {
            max_area_proxy = 320.0F * 180.0F;
            has_large_or_resp = true;
        }
        const std::size_t cap_toks = count_text_units(!item.caption.empty() ? item.caption : item.plain_text);
        float vis_mass = 12.0F + std::log1p(std::max(0.0F, max_area_proxy)) + static_cast<float>(cap_toks);
        if (has_large_or_resp) vis_mass *= 1.35F;
        const bool discounted = item.is_ad_or_tracker_media || item.in_nav_or_aside || item.in_header_or_footer;
        if (item.is_ad_or_tracker_media) {
            vis_mass = 1.0F;
        } else if (discounted) {
            vis_mass *= 0.15F;
        }
        out.token_mass = std::max(text_tok_mass, std::max(1.0F, vis_mass));
        out.entropy = std::max(text_entropy, discounted ? 0.15F : 0.65F);
        const float nl_factor = item.is_ad_or_tracker_media
            ? 0.05F
            : (discounted ? std::clamp(1.0F - item.link_text_ratio, 0.0F, 0.35F)
                          : std::clamp(1.0F - item.link_text_ratio, 0.30F, 1.0F));
        out.eff_info_mass = out.token_mass * nl_factor * out.entropy;
    } else {
        out.token_mass = text_tok_mass;
        out.entropy = text_entropy;
        out.eff_info_mass = out.token_mass * std::clamp(1.0F - item.link_text_ratio, 0.0F, 1.0F) * out.entropy;
    }

    if (units.size() >= 2U) {
        static constexpr std::array<std::uint64_t, 4> kSeeds{
            0x9E3779B97F4A7C15ULL, 0xBF58476D1CE4E5B9ULL,
            0x94D049BB133111EBULL, 0xD6E8FEB86659FD93ULL};
        std::array<std::uint64_t, 4> mins;
        mins.fill(std::numeric_limits<std::uint64_t>::max());
        out.bigrams.reserve(units.size() - 1U);
        for (std::size_t idx = 0U; idx + 1U < units.size(); ++idx) {
            const std::uint64_t bg = mix64(
                units[idx] ^ (units[idx + 1U] * 0x9E3779B97F4A7C15ULL + 0x517CC1B727220A95ULL));
            out.bigrams.push_back(bg);
            for (std::size_t lane = 0U; lane < 4U; ++lane) {
                std::uint64_t mh = mix64(bg ^ kSeeds[lane]);
                if (mh == 0ULL) mh = 1ULL;
                if (mh < mins[lane]) mins[lane] = mh;
            }
        }
        out.submod_sig = mins;
    }
    return out;
}

std::uint8_t classify_cherry_flags(const html::CherryCandidateItem& item) noexcept {
    using K = html::CherryItemKind;
    switch (item.kind) {
        case K::heading: return micro_ml::kCherryFlagHeading;
        case K::code_block:
        case K::math_block: return micro_ml::kCherryFlagCode;
        case K::data_table: return micro_ml::kCherryFlagTable;
        case K::figure_or_image:
        case K::demo_block: return micro_ml::kCherryFlagMedia;
        default: return micro_ml::kCherryFlagProse;
    }
}

struct CompressedCherryTree {
    std::uint32_t num_nodes{0U};
    std::vector<std::uint32_t> parent_of{};
    std::vector<std::uint32_t> chain_len{};
    std::vector<std::uint32_t> leaf_tree_node{};
    std::vector<std::vector<std::uint32_t>> children{};
};

CompressedCherryTree build_compressed_cherry_tree(const html::CherryDomDocument& doc, std::size_t n_items) {
    CompressedCherryTree ct;
    if (n_items == 0U) return ct;
    struct TrieNode { std::vector<std::uint32_t> ch{}; bool has_item{false}; };
    std::vector<TrieNode> trie(1U);
    std::unordered_map<std::uint64_t, std::uint32_t> edge_map;
    edge_map.reserve(n_items * 2U + 16U);
    std::vector<std::uint32_t> item_trie(n_items, 0U);
    constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

    for (std::size_t t = 0U; t < n_items; ++t) {
        std::uint32_t cur = 0U;
        const auto& anc = doc.items[t].ancestor_node_ids;
        for (std::size_t i = (!anc.empty() && anc[0] == 0U) ? 1U : 0U; i < anc.size(); ++i) {
            const std::uint64_t key =
                (static_cast<std::uint64_t>(cur) << 32U) | static_cast<std::uint64_t>(anc[i]);
            const auto [it, inserted] = edge_map.emplace(key, static_cast<std::uint32_t>(trie.size()));
            if (inserted) {
                const std::uint32_t nxt = it->second;
                trie[cur].ch.push_back(nxt);
                trie.emplace_back();
            }
            cur = it->second;
        }
        trie[cur].has_item = true;
        item_trie[t] = cur;
    }

    std::vector<std::uint32_t> trie_to_comp(trie.size(), kNone);
    struct Frame { std::uint32_t tu, cp, cl; };
    std::vector<Frame> st{Frame{0U, 0U, 0U}};
    while (!st.empty()) {
        const Frame fr = st.back();
        st.pop_back();
        std::uint32_t u = fr.tu;
        std::uint32_t cl = fr.cl;
        if (u != 0U) {
            while (!trie[u].has_item && trie[u].ch.size() == 1U) {
                u = trie[u].ch[0];
                ++cl;
            }
        }
        const std::uint32_t cid = static_cast<std::uint32_t>(ct.parent_of.size());
        trie_to_comp[u] = cid;
        ct.parent_of.push_back((cid == 0U) ? 0U : fr.cp);
        ct.chain_len.push_back(cl);
        ct.children.emplace_back();
        if (cid > 0U) ct.children[fr.cp].push_back(cid);
        for (std::size_t idx = trie[u].ch.size(); idx-- > 0U;) {
            st.push_back(Frame{trie[u].ch[idx], cid, 1U});
        }
    }

    ct.num_nodes = static_cast<std::uint32_t>(ct.parent_of.size());
    ct.leaf_tree_node.assign(n_items, 0U);
    for (std::size_t t = 0U; t < n_items; ++t) {
        ct.leaf_tree_node[t] = (trie_to_comp[item_trie[t]] < ct.num_nodes) ? trie_to_comp[item_trie[t]] : 0U;
    }
    return ct;
}

}

std::uint64_t math_cherry_v6_schema_hash() noexcept {
    return micro_ml::fnv1a_64("sentinel.html.math_cherry_v6.64f.8e.12m.v2.zerovocab.bin");
}

micro_ml::MathCherryV6Dims default_math_cherry_v6_dims() noexcept {
    micro_ml::MathCherryV6Dims d;
    d.node_features = kCherryV6NumNodeFeatures;
    d.node_hidden1 = 96U;
    d.node_hidden2 = 48U;
    d.edge_features = kCherryV6NumEdgeFeatures;
    d.edge_hidden = 16U;
    d.doc_posterior_features = 16U + kCherryV6NumDocMetaFeatures;
    d.doc_hidden = 24U;
    d.doc_outputs = 4U;
    return d;
}

BuiltMathCherryV6Inputs build_math_cherry_v6_inputs(
    const html::CherryDomDocument& doc,
    std::size_t max_items) {
    BuiltMathCherryV6Inputs built;
    const std::size_t n_items = std::min(doc.items.size(), max_items);

    std::vector<ItemLexicalInfo> lex(n_items);
    std::vector<float> item_title_ov(n_items, 0.0F);
    std::unordered_map<std::uint64_t, std::uint32_t> bg_df;
    bg_df.reserve(n_items * 12U + 16U);

    float max_info_mass = 1e-6F;
    double tot_eff_info = 0.0;
    double lr_sum = 0.0;
    float best_title_sc = 0.0F;
    std::size_t best_title_idx = n_items;
    std::size_t code_table_cnt = 0U;
    std::size_t short_link_cnt = 0U;
    std::size_t long_prose_cnt = 0U;
    std::vector<std::uint64_t> uniq_bg;

    for (std::size_t t = 0U; t < n_items; ++t) {
        const auto& item = doc.items[t];
        lex[t] = analyze_item_lexical(item);
        max_info_mass = std::max(max_info_mass, lex[t].eff_info_mass);
        tot_eff_info += static_cast<double>(lex[t].eff_info_mass);
        lr_sum += static_cast<double>(item.link_text_ratio);

        if (item.kind == html::CherryItemKind::code_block ||
            item.kind == html::CherryItemKind::data_table ||
            item.kind == html::CherryItemKind::math_block) {
            ++code_table_cnt;
        }
        if (lex[t].token_mass <= 8.0F && item.link_text_ratio >= 0.5F) ++short_link_cnt;
        if (lex[t].token_mass >= 25.0F && item.link_text_ratio < 0.25F) ++long_prose_cnt;

        if (!lex[t].bigrams.empty()) {
            uniq_bg = lex[t].bigrams;
            std::sort(uniq_bg.begin(), uniq_bg.end());
            uniq_bg.erase(std::unique(uniq_bg.begin(), uniq_bg.end()), uniq_bg.end());
            for (const std::uint64_t bg : uniq_bg) ++bg_df[bg];
        }

        float ov = item.title_overlap_ratio;
        if (!doc.metadata.og_title.empty()) {
            ov = std::max(ov, html::compute_title_overlap_ratio(item.plain_text, doc.metadata.og_title));
        }
        if (!doc.metadata.json_ld_headline.empty()) {
            ov = std::max(ov, html::compute_title_overlap_ratio(item.plain_text, doc.metadata.json_ld_headline));
        }
        item_title_ov[t] = ov;
        if (item.kind == html::CherryItemKind::heading && item.heading_level >= 1U && item.heading_level <= 3U &&
            (best_title_idx == n_items || ov > best_title_sc)) {
            best_title_sc = ov;
            best_title_idx = t;
        }
    }
    if (best_title_idx == n_items) {
        for (std::size_t t = 0U; t < n_items; ++t) {
            if (item_title_ov[t] > best_title_sc) {
                best_title_sc = item_title_ov[t];
                best_title_idx = t;
            }
        }
    }

    std::vector<float> blk_nov(n_items, 0.0F);
    std::vector<float> blk_rep(n_items, 0.0F);
    for (std::size_t t = 0U; t < n_items; ++t) {
        const auto& bgs = lex[t].bigrams;
        if (bgs.empty()) continue;
        std::size_t nc = 0U, rc = 0U;
        for (const std::uint64_t bg : bgs) {
            const auto it = bg_df.find(bg);
            const std::uint32_t df = (it != bg_df.end()) ? it->second : 1U;
            if (df <= 2U) ++nc;
            if (df >= 4U) ++rc;
        }
        blk_nov[t] = static_cast<float>(nc) / static_cast<float>(bgs.size());
        blk_rep[t] = static_cast<float>(rc) / static_cast<float>(bgs.size());
    }

    const CompressedCherryTree ct = build_compressed_cherry_tree(doc, n_items);
    const std::uint32_t V = ct.num_nodes;
    built.input.num_tree_nodes = V;
    built.input.leaf_tree_node = ct.leaf_tree_node;

    if (n_items > 0U && V > 0U) {
        std::vector<double> sub_nl(V, 0.0), sub_clean_nl(V, 0.0), sub_lc(V, 0.0), sub_items(V, 0.0);
        std::vector<double> sub_tok(V, 0.0), sub_bits(V, 0.0), sub_short_meta(V, 0.0), sub_prose(V, 0.0);
        std::vector<double> sub_comment_boiler(V, 0.0), sub_high_link(V, 0.0);
        std::vector<std::uint8_t> node_kind(V, 255U);
        std::vector<std::uint8_t> node_has_media(V, 0U);

        for (std::size_t t = 0U; t < n_items; ++t) {
            const auto& item = doc.items[t];
            const std::uint32_t u = ct.leaf_tree_node[t];
            const std::size_t lch = std::min(item.link_char_count, item.char_count);
            const double visual_nl = (item.kind == html::CherryItemKind::figure_or_image ||
                                      item.kind == html::CherryItemKind::demo_block) &&
                                     !item.is_ad_or_tracker_media && !item.in_nav_or_aside && !item.in_header_or_footer
                ? 40.0
                : 0.0;
            const double item_nl = static_cast<double>(item.char_count - lch) + visual_nl;
            sub_nl[u] += item_nl;
            if (!item.has_comment_class && !item.has_boiler_class &&
                !item.in_nav_or_aside && !item.in_header_or_footer) {
                sub_clean_nl[u] += item_nl;
            }
            sub_lc[u] += static_cast<double>(lch);
            sub_items[u] += 1.0;
            sub_tok[u] += static_cast<double>(lex[t].token_mass);
            sub_bits[u] += static_cast<double>(lex[t].eff_info_mass);
            if (lex[t].token_mass <= 14.0F &&
                (item.digit_count >= 2U || item.has_date_pattern || item.link_text_ratio >= 0.5F)) {
                sub_short_meta[u] += 1.0;
            }
            if ((item.kind == html::CherryItemKind::prose || item.kind == html::CherryItemKind::blockquote ||
                 item.kind == html::CherryItemKind::code_block) &&
                lex[t].token_mass >= 12.0F && item.link_text_ratio < 0.35F) {
                sub_prose[u] += 1.0;
            }
            if (item.has_comment_class || item.has_boiler_class || item.in_nav_or_aside || item.in_header_or_footer) {
                sub_comment_boiler[u] += 1.0;
            }
            if (item.link_text_ratio >= 0.5F) {
                sub_high_link[u] += 1.0;
            }
            if (item.kind == html::CherryItemKind::figure_or_image || item.kind == html::CherryItemKind::demo_block) {
                node_has_media[u] = 1U;
            }
            if (node_kind[u] == 255U) node_kind[u] = static_cast<std::uint8_t>(item.kind);
        }
        for (std::uint32_t v = V - 1U; v >= 1U; --v) {
            const std::uint32_t p = ct.parent_of[v];
            sub_nl[p] += sub_nl[v];
            sub_clean_nl[p] += sub_clean_nl[v];
            sub_lc[p] += sub_lc[v];
            sub_items[p] += sub_items[v];
            sub_tok[p] += sub_tok[v];
            sub_bits[p] += sub_bits[v];
            sub_short_meta[p] += sub_short_meta[v];
            sub_prose[p] += sub_prose[v];
            sub_comment_boiler[p] += sub_comment_boiler[v];
            sub_high_link[p] += sub_high_link[v];
            if (node_has_media[v] != 0U) node_has_media[p] = 1U;
        }

        std::vector<double> ctd(V, 0.0);
        std::uint32_t fallback_peak_node = 0U;
        double max_ctd = -1.0;
        std::uint32_t peak_node = 0U;
        double best_peak_score = 0.0;
        for (std::uint32_t v = 0U; v < V; ++v) {
            ctd[v] = (sub_nl[v] / std::max(1.0, sub_items[v])) *
                std::log2(2.0 + sub_nl[v] / std::max(1.0, sub_lc[v]));
            if (v > 0U && sub_items[v] >= 1.0 && ctd[v] > max_ctd) {
                max_ctd = ctd[v];
                fallback_peak_node = v;
            }
            if (v > 0U && sub_items[v] >= 1.0 && sub_clean_nl[v] > 0.0) {
                const double denom_items = std::pow(std::max(1.0, sub_items[v]), 0.35);
                const double noise_denom = std::max(1.0, sub_lc[v] + 24.0 * sub_comment_boiler[v]);
                const double psc = (sub_clean_nl[v] / denom_items) *
                    std::log2(2.0 + sub_clean_nl[v] / noise_denom);
                if (psc > best_peak_score) {
                    best_peak_score = psc;
                    peak_node = v;
                }
            }
        }
        if (best_peak_score <= 0.0) {
            peak_node = fallback_peak_node;
        }
        const double max_ctd_safe = std::max(1e-6, (max_ctd < 0.0) ? ctd[0U] : max_ctd);

        std::vector<std::uint8_t> is_desc(V, 0U);
        is_desc[peak_node] = 1U;
        for (std::uint32_t v = 1U; v < V; ++v) {
            if (is_desc[ct.parent_of[v]] != 0U) is_desc[v] = 1U;
        }

        std::vector<std::int32_t> anc_d(V, -1);
        for (std::uint32_t cur = peak_node, dist = 0U;; cur = ct.parent_of[cur], ++dist) {
            anc_d[cur] = static_cast<std::int32_t>(dist);
            if (cur == 0U) break;
        }
        std::vector<std::uint32_t> dist_peak(V, 0U);
        dist_peak[0U] = static_cast<std::uint32_t>(std::max<std::int32_t>(0, anc_d[0U]));
        for (std::uint32_t v = 1U; v < V; ++v) {
            dist_peak[v] = (anc_d[v] >= 0) ? static_cast<std::uint32_t>(anc_d[v]) : (dist_peak[ct.parent_of[v]] + 1U);
        }

        std::vector<float> n_iso(V, 0.0F), n_cv(V, 0.0F), n_mdl(V, 0.0F);
        std::vector<std::uint8_t> dom_ch_kind(V, 255U);
        std::vector<float> local_card_score(V, 0.0F);
        for (std::uint32_t p = 0U; p < V; ++p) {
            const auto& chs = ct.children[p];
            const std::size_t kp = chs.size();
            if (kp == 0U) {
                n_mdl[p] = static_cast<float>(std::log1p(std::max(0.0, sub_bits[p])) / 6.0);
                continue;
            }
            std::unordered_map<std::uint32_t, std::uint32_t> scnt;
            std::unordered_map<std::uint8_t, std::uint32_t> kcnt;
            std::unordered_map<std::uint32_t, std::uint32_t> card_cnt;
            std::uint32_t multi_children = 0U;
            std::uint32_t meta_children = 0U;
            std::uint32_t cb_children = 0U;
            std::uint32_t hl_children = 0U;
            double sum_t = 0.0;
            for (const std::uint32_t c : chs) {
                const std::uint32_t hlr = ((sub_lc[c] / std::max(1.0, sub_nl[c] + sub_lc[c])) > 0.5) ? 1U : 0U;
                const double st = sub_tok[c];
                const std::uint32_t tb = (st < 8.0) ? 0U : ((st < 32.0) ? 1U : ((st < 128.0) ? 2U : 3U));
                ++scnt[(static_cast<std::uint32_t>(node_kind[c]) << 4U) | (hlr << 2U) | tb];
                ++kcnt[node_kind[c]];
                sum_t += st;

                const bool is_multi = (sub_items[c] >= 2.0);
                const bool has_meta = (sub_short_meta[c] >= 1.0);
                if (is_multi) ++multi_children;
                if (has_meta) ++meta_children;
                if (sub_comment_boiler[c] >= 1.0) ++cb_children;
                if (sub_high_link[c] >= 1.0) ++hl_children;
                const std::uint32_t has_cb = (sub_comment_boiler[c] >= 1.0) ? 1U : 0U;
                const std::uint32_t csig = ((has_meta ? 1U : 0U) << 1U) | has_cb;
                if (is_multi) ++card_cnt[csig];
            }
            std::uint32_t max_sc = 0U, max_kc = 0U, max_multi_rep = 0U;
            for (const auto& [k, cnt] : scnt) { (void)k; max_sc = std::max(max_sc, cnt); }
            for (const auto& [kk, cnt] : kcnt) { if (cnt > max_kc) { max_kc = cnt; dom_ch_kind[p] = kk; } }
            for (const auto& [ck, cnt] : card_cnt) { (void)ck; max_multi_rep = std::max(max_multi_rep, cnt); }

            n_iso[p] = static_cast<float>(max_sc) / static_cast<float>(kp);
            const double mean_t = sum_t / static_cast<double>(kp);
            double var_t = 0.0;
            for (const std::uint32_t c : chs) { const double df = sub_tok[c] - mean_t; var_t += df * df; }
            n_cv[p] = static_cast<float>(std::sqrt(var_t / static_cast<double>(kp)) / (mean_t + 1.0));
            const double den = 1.0 + static_cast<double>(kp) * (1.0 + static_cast<double>(n_iso[p]));
            n_mdl[p] = static_cast<float>(std::log1p(std::max(0.0, sub_bits[p] / den)) / 6.0);

            const float multi_frac = static_cast<float>(multi_children) / static_cast<float>(kp);
            const float meta_frac = static_cast<float>(meta_children) / static_cast<float>(kp);
            const float cb_frac = static_cast<float>(cb_children) / static_cast<float>(kp);
            const float hl_frac = static_cast<float>(hl_children) / static_cast<float>(kp);
            if (p > 0U && p != peak_node && anc_d[p] < 0 && kp >= 4U &&
                (is_desc[p] == 0U || cb_frac >= 0.5F) &&
                (meta_frac >= 0.30F || cb_frac >= 0.30F || hl_frac >= 0.40F)) {
                if (max_multi_rep >= 4U) {
                    const float rep_ratio = static_cast<float>(max_multi_rep) / static_cast<float>(kp);
                    const float vol = std::min(1.0F, std::log1p(static_cast<float>(max_multi_rep)) / std::log1p(10.0F));
                    local_card_score[p] = std::clamp(
                        rep_ratio * vol * (0.40F + 0.60F * std::max({multi_frac, meta_frac, cb_frac})),
                        0.0F, 1.0F);
                } else if (is_desc[p] == 0U && max_sc >= 5U && meta_frac >= 0.45F &&
                           (cb_frac >= 0.5F || hl_frac >= 0.6F) &&
                           !(dom_ch_kind[p] == static_cast<std::uint8_t>(html::CherryItemKind::list_item) &&
                             cb_frac < 0.5F)) {
                    const float vol = std::min(1.0F, std::log1p(static_cast<float>(max_sc)) / std::log1p(12.0F));
                    local_card_score[p] = std::clamp(n_iso[p] * vol * meta_frac * 0.85F, 0.0F, 1.0F);
                }
            }
        }

        std::vector<float> max_nonroot_anc_iso(V, 0.0F);
        std::vector<float> anc_card_score(V, 0.0F);
        for (std::uint32_t v = 1U; v < V; ++v) {
            const std::uint32_t p = ct.parent_of[v];
            max_nonroot_anc_iso[v] = (p > 0U) ? std::max(max_nonroot_anc_iso[p], n_iso[p]) : 0.0F;
            anc_card_score[v] = std::max(anc_card_score[p], local_card_score[v]);
        }

        built.input.tree_edges.reserve(V - 1U);
        for (std::uint32_t v = 1U; v < V; ++v) {
            const std::uint32_t p = ct.parent_of[v];
            const float matches_dom = (dom_ch_kind[p] != 255U && node_kind[v] == dom_ch_kind[p]) ? 1.0F : 0.0F;
            const float log_fan = std::log1p(static_cast<float>(ct.children[p].size())) / 4.0F;
            const float ctd_drop = std::fabs(
                static_cast<float>(ctd[p] / max_ctd_safe) - static_cast<float>(ctd[v] / max_ctd_safe));
            const float clen = std::min(static_cast<float>(ct.chain_len[v]) / 6.0F, 2.0F);
            const float card_jump = std::fabs(anc_card_score[v] - anc_card_score[p]);
            const float media_under_prose =
                (node_has_media[v] != 0U && (sub_prose[p] >= 2.0 || is_desc[p] != 0U)) ? 1.0F : 0.0F;
            built.input.tree_edges.push_back(micro_ml::MathCherryV6TreeEdge{
                p, v,
                {1.0F, n_iso[p], matches_dom, log_fan, ctd_drop, clen, card_jump, media_under_prose},
            });
        }

        std::vector<float> pre_m_fast(n_items, 0.0F), pre_m_slow(n_items, 0.0F);
        std::vector<float> cdf_m(n_items, 0.0F);
        std::vector<std::size_t> major_jumps_prefix(n_items, 0U);
        std::vector<std::size_t> prev_h_idx(n_items, n_items);

        float ema_mf = 0.0F, ema_ms = 0.0F;
        std::size_t cur_h = n_items;
        const double tot_info_safe = std::max(1e-6, tot_eff_info);
        double running_info = 0.0;
        for (std::size_t t = 0U; t < n_items; ++t) {
            pre_m_fast[t] = ema_mf;
            pre_m_slow[t] = ema_ms;
            cdf_m[t] = static_cast<float>(running_info / tot_info_safe);
            running_info += static_cast<double>(lex[t].eff_info_mass);
            const float mt = lex[t].eff_info_mass / max_info_mass;
            ema_mf = 0.75F * ema_mf + 0.25F * mt;
            ema_ms = 0.96F * ema_ms + 0.04F * mt;
            if (t > 0U) {
                major_jumps_prefix[t] = major_jumps_prefix[t - 1U] +
                    (doc.items[t].lca_jump_prev >= 4U ? 1U : 0U);
            }
            if (doc.items[t].kind == html::CherryItemKind::heading &&
                doc.items[t].heading_level >= 1U && doc.items[t].heading_level <= 4U) {
                cur_h = t;
            }
            prev_h_idx[t] = cur_h;
        }

        built.input.nodes.reserve(n_items);
        for (std::size_t t = 0U; t < n_items; ++t) {
            const auto& item = doc.items[t];
            const auto& lx = lex[t];
            const std::uint32_t u = ct.leaf_tree_node[t];
            const std::uint32_t p = ct.parent_of[u];
            const std::uint32_t gp = ct.parent_of[p];

            micro_ml::MathCherryV6NodeInput inp;
            inp.features.assign(kCherryV6NumNodeFeatures, 0.0F);
            auto& f = inp.features;

            const std::size_t k_idx = static_cast<std::size_t>(item.kind);
            if (k_idx < 10U) f[k_idx] = 1.0F;
            f[10] = (item.kind == html::CherryItemKind::heading && item.heading_level == 1U) ? 1.0F : 0.0F;
            f[11] = (item.kind == html::CherryItemKind::heading &&
                     (item.heading_level == 2U || item.heading_level == 3U)) ? 1.0F : 0.0F;
            f[12] = item.in_article_tag ? 1.0F : 0.0F;
            f[13] = item.in_main_tag ? 1.0F : 0.0F;
            f[14] = item.in_nav_or_aside ? 1.0F : 0.0F;
            f[15] = item.in_header_or_footer ? 1.0F : 0.0F;
            f[16] = (!item.code_language.empty() || item.has_math || item.kind == html::CherryItemKind::math_block)
                ? 1.0F : 0.0F;
            f[17] = ((item.has_visual_media || !item.images.empty()) && !item.is_ad_or_tracker_media) ? 1.0F : 0.0F;

            const float ch = static_cast<float>(std::max<std::size_t>(item.char_count, 1U));
            f[18] = lx.entropy;
            f[19] = std::log1p(std::max(0.0F, lx.eff_info_mass)) / 6.0F;
            f[20] = lx.eff_info_mass / max_info_mass;
            f[21] = static_cast<float>(static_cast<double>(lx.eff_info_mass) / tot_info_safe);
            f[22] = std::log1p(lx.token_mass) / 6.0F;
            f[23] = std::log1p(static_cast<float>(item.punctuation_count) / std::max(1.0F, lx.token_mass));
            f[24] = static_cast<float>(item.cjk_char_count) / ch;
            f[25] = static_cast<float>(item.uppercase_count + item.digit_count) / ch;
            f[26] = item.link_text_ratio;
            f[27] = std::log1p(static_cast<float>(item.link_char_count)) / 5.0F;

            f[28] = static_cast<float>(std::log1p(std::max(0.0, sub_nl[p])) / 8.0);
            f[29] = static_cast<float>(sub_lc[p] / std::max(1.0, sub_nl[p] + sub_lc[p]));
            f[30] = static_cast<float>(std::log1p(std::max(0.0, ctd[p])) / 8.0);
            f[31] = static_cast<float>(ctd[p] / max_ctd_safe);
            f[32] = static_cast<float>(ctd[gp] / max_ctd_safe);
            f[33] = (is_desc[u] != 0U) ? 1.0F : 0.0F;
            f[34] = std::min(static_cast<float>(dist_peak[u]) / 12.0F, 2.0F);
            f[35] = std::log1p(static_cast<float>(item.dom_depth)) / 4.0F;
            f[36] = std::min(static_cast<float>(item.lca_jump_prev) / 8.0F, 2.0F);
            f[37] = std::min(static_cast<float>(item.lca_jump_next) / 8.0F, 2.0F);
            f[38] = std::log1p(static_cast<float>(ct.children[p].size())) / 4.0F;
            f[39] = n_iso[p];
            f[40] = max_nonroot_anc_iso[u];
            f[41] = std::min(n_cv[p], 3.0F);
            f[42] = n_mdl[p];
            f[43] = item.has_content_class ? 1.0F : 0.0F;
            f[44] = (item.has_date_pattern || item.has_byline_cue) ? 1.0F : 0.0F;
            f[45] = anc_card_score[u];

            f[46] = (n_items > 1U) ? (static_cast<float>(t) / static_cast<float>(n_items - 1U)) : 0.0F;
            f[47] = cdf_m[t];
            f[48] = blk_nov[t];
            f[49] = blk_rep[t];
            f[50] = item_title_ov[t];
            f[51] = (best_title_idx < n_items)
                ? static_cast<float>(std::tanh((static_cast<double>(t) - static_cast<double>(best_title_idx)) / 3.0))
                : 0.0F;
            f[52] = (best_title_idx < n_items)
                ? static_cast<float>(std::exp(-std::fabs(static_cast<double>(t) - static_cast<double>(best_title_idx)) / 2.5))
                : 0.0F;
            f[53] = (best_title_idx < n_items)
                ? std::min(
                    static_cast<float>(
                        (major_jumps_prefix[t] >= major_jumps_prefix[best_title_idx])
                            ? (major_jumps_prefix[t] - major_jumps_prefix[best_title_idx])
                            : (major_jumps_prefix[best_title_idx] - major_jumps_prefix[t])) / 4.0F,
                    2.0F)
                : 0.0F;
            f[54] = (prev_h_idx[t] < n_items) ? item_title_ov[prev_h_idx[t]] : 0.0F;
            f[55] = (prev_h_idx[t] < n_items)
                ? static_cast<float>(std::tanh(static_cast<double>(t - prev_h_idx[t]) / 8.0))
                : 1.0F;
            f[56] = pre_m_fast[t];
            f[57] = pre_m_slow[t];
            f[58] = item.has_comment_class ? 1.0F : 0.0F;
            f[59] = item.has_boiler_class ? 1.0F : 0.0F;
            f[60] = (t > 0U) ? (lex[t - 1U].eff_info_mass / max_info_mass) : 0.0F;
            f[61] = (t + 1U < n_items) ? (lex[t + 1U].eff_info_mass / max_info_mass) : 0.0F;
            f[62] = static_cast<float>(sub_comment_boiler[p] / std::max(1.0, sub_items[p]));
            f[63] = item.has_tail_boiler_cue ? 1.0F : 0.0F;

            inp.submod_sig = lx.submod_sig;
            inp.token_mass = lx.token_mass;
            inp.info_entropy = lx.entropy;
            inp.flags = classify_cherry_flags(item);
            built.input.nodes.push_back(std::move(inp));
        }
    }

    built.input.doc_meta_features = {
        std::log1p(static_cast<float>(n_items)) / 6.0F,
        std::log1p(static_cast<float>(doc.total_text_chars)) / 10.0F,
        (doc.total_text_chars > 0U)
            ? (static_cast<float>(doc.total_cjk_chars) / static_cast<float>(doc.total_text_chars))
            : 0.0F,
        (n_items > 0U) ? static_cast<float>(lr_sum / static_cast<double>(n_items)) : 0.0F,
        (doc.metadata.has_json_ld_article || doc.metadata.has_og_article) ? 1.0F : 0.0F,
        (doc.metadata.has_json_ld_product || doc.metadata.has_og_product) ? 1.0F : 0.0F,
        std::log1p(static_cast<float>(doc.metadata.form_count)) / 3.0F,
        std::log1p(static_cast<float>(doc.metadata.nav_count)) / 3.0F,
        std::log1p(static_cast<float>(doc.images.size())) / 4.0F,
        (n_items > 0U) ? (static_cast<float>(code_table_cnt) / static_cast<float>(n_items)) : 0.0F,
        (n_items > 0U) ? (static_cast<float>(short_link_cnt) / static_cast<float>(n_items)) : 0.0F,
        (n_items > 0U) ? (static_cast<float>(long_prose_cnt) / static_cast<float>(n_items)) : 0.0F,
    };
    return built;
}

}
