#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>

#include "sentinel/article/article_engine.hpp"
#include "sentinel/html/html_renderer.hpp"
#include "sentinel/micro_ml/embedded_weights.hpp"
#include "sentinel/upstream/json.hpp"
#include "sentinel/upstream/sha256.hpp"
#include "sentinel/upstream/test_harness.hpp"

namespace {

constexpr std::string_view kSampleArticleHtml = R"HTML(<!DOCTYPE html>
<html lang="zh-CN">
<head>
  <meta charset="utf-8">
  <title>CSS Grid 网格布局完整教程 - 技术博客</title>
  <meta name="author" content="测试作者">
  <meta property="article:published_time" content="2026-12-20">
</head>
<body>
  <header>
    <nav class="site-nav"><a href="/">首页</a><a href="/about">关于</a><a href="/login">登录</a></nav>
    <div class="ad-banner">限时优惠广告：点击立即领取大额优惠券！</div>
  </header>
  <main>
    <article class="post-content">
      <h1>CSS Grid 网格布局完整教程</h1>
      <p>网格布局（Grid）是最强大的 CSS 布局方案。它将网页划分成一个个网格，可以任意组合不同的网格，做出各种各样的布局效果。</p>
      <figure>
        <img src="/assets/grid-overview.png" alt="CSS Grid 网格结构示意图" width="640" height="360">
        <figcaption>图 1：容器与项目构成的二维网格区域</figcaption>
      </figure>
      <h2>基础属性对比表</h2>
      <table>
        <thead><tr><th>属性</th><th>作用</th><th>示例</th></tr></thead>
        <tbody>
          <tr><td><code>display</code></td><td>声明网格容器</td><td><code>grid</code></td></tr>
          <tr><td><code>grid-template-columns</code></td><td>定义列宽轨道</td><td><code>repeat(3, 1fr)</code></td></tr>
        </tbody>
      </table>
      <h2>核心代码示例</h2>
      <pre class="line-numbers"><code class="language-css"><span class="line-numbers-rows"><span>1</span><span>2</span><span>3</span></span>.container {
  display: grid;
  grid-template-columns: repeat(3, 1fr);
}</code></pre>
      <p>在实际项目中，网格布局常与公式 <span class="katex"><annotation encoding="application/x-tex">W = \sum_{i=1}^{n} w_i</annotation></span> 一起用于弹性轨道计算。</p>
      <div class="post-pager"><a href="/prev" rel="prev">上一篇</a><a href="/next" rel="next">下一篇</a></div>
    </article>
    <section id="comments" class="comment-list">
      <h3>留言评论</h3>
      <div class="comment-item"><p>沙发！写得真好，收藏了！</p></div>
      <div class="comment-item"><p>请问兼容性怎么样？IE11 支持吗？</p></div>
    </section>
  </main>
  <footer class="site-footer"><a href="/privacy">隐私政策</a> · Copyright 2026</footer>
</body>
</html>)HTML";

void test_embedded_weights_and_file_parity(sentinel::test::Context& ctx) {
    const auto embedded = sentinel::micro_ml::embedded_math_cherry_v6_sxm();
    EXPECT_EQ(ctx, embedded.size(), std::size_t{23227U});

    const auto digest = sentinel::sha256_hex(
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(embedded.data()), embedded.size()));
    EXPECT_EQ(
        ctx,
        digest,
        std::string("a1d158ef26594ba2ca7cf58cb9b8d5d97630d7dfa6c13928498375be54341a49"));

    auto eng_embedded = sentinel::article::ArticleEngine::create_default();
    EXPECT_TRUE(ctx, eng_embedded.has_value());
    if (!eng_embedded) return;
    EXPECT_TRUE(ctx, eng_embedded.value().is_math_cherry_v6());

    const std::filesystem::path model_path =
        std::filesystem::path(CHERRY_MD_SOURCE_DIR) / "models" / "math_cherry_v6.sxm";
    auto eng_file = sentinel::article::ArticleEngine::create_from_file(model_path);
    EXPECT_TRUE(ctx, eng_file.has_value());
    if (!eng_file) return;

    const auto url = "https://example.org/blog/css-grid";
    auto r1 = eng_embedded.value().extract_unified(
        kSampleArticleHtml, url, "cherry-md-v6", sentinel::article::ExtractOptions{true, true});
    auto r2 = eng_file.value().extract_unified(
        kSampleArticleHtml, url, "cherry-md-v6", sentinel::article::ExtractOptions{true, true});
    EXPECT_TRUE(ctx, r1.has_value());
    EXPECT_TRUE(ctx, r2.has_value());
    if (!r1 || !r2) return;

    const std::string md1 = sentinel::html::render_article_markdown(r1.value().article);
    const std::string md2 = sentinel::html::render_article_markdown(r2.value().article);
    EXPECT_EQ(ctx, md1, md2);
    EXPECT_EQ(ctx, r1.value().article.clean_html, r2.value().article.clean_html);
}

void test_extraction_quality_and_json_contract(sentinel::test::Context& ctx) {
    auto eng_res = sentinel::article::ArticleEngine::create_default();
    EXPECT_TRUE(ctx, eng_res.has_value());
    if (!eng_res) return;

    const auto url = "https://example.org/blog/css-grid";
    auto ext_res = eng_res.value().extract_unified(
        kSampleArticleHtml, url, "cherry-md-v6", sentinel::article::ExtractOptions{true, true});
    EXPECT_TRUE(ctx, ext_res.has_value());
    if (!ext_res) return;
    const auto& out = ext_res.value();

    EXPECT_TRUE(ctx, out.route.doc_worth_retaining);
    EXPECT_TRUE(ctx, out.route.doc_keep_prob > 0.5);

    const std::string md = sentinel::html::render_article_markdown(out.article);
    EXPECT_TRUE(ctx, md.find("网格布局（Grid）是最强大的 CSS 布局方案") != std::string::npos);
    EXPECT_TRUE(ctx, md.find("![CSS Grid 网格结构示意图](https://example.org/assets/grid-overview.png)") != std::string::npos);
    EXPECT_TRUE(ctx, md.find("| 属性 | 作用 | 示例 |") != std::string::npos);
    EXPECT_TRUE(ctx, md.find("```css") != std::string::npos);
    EXPECT_TRUE(ctx, md.find("grid-template-columns: repeat(3, 1fr);") != std::string::npos);
    EXPECT_TRUE(ctx, md.find("限时优惠广告") == std::string::npos);
    EXPECT_TRUE(ctx, md.find("沙发！写得真好") == std::string::npos);
    EXPECT_TRUE(ctx, md.find("隐私政策") == std::string::npos);

    const std::string json_str = sentinel::article::format_unified_analyze_json(
        out, url, kSampleArticleHtml.size(), 1.25);
    auto parsed = sentinel::parse_json(json_str);
    EXPECT_TRUE(ctx, parsed.has_value());
    if (!parsed) return;
    EXPECT_TRUE(ctx, parsed.value().is_object());
    EXPECT_EQ(ctx, parsed.value().at("final_url").as_string(), std::string(url));
    EXPECT_TRUE(ctx, parsed.value().at("content_markdown").as_string().find("grid-template-columns") != std::string::npos);
    EXPECT_TRUE(ctx, !parsed.value().at("annotated_html").as_string().empty());
    EXPECT_TRUE(ctx, !parsed.value().at("trace").as_array().empty());

    const std::string media_html =
        "<!DOCTYPE html><html><body><main><article><h1>云文档</h1>"
        "<p>正文内容用于验证快照不会自动播放网页中的宣传视频与语音。</p>"
        "<video autoplay src=\"https://aliyun.example.com/promo.mp4\"></video>"
        "<audio autoplay src=\"https://aliyun.example.com/tts.mp3\"></audio>"
        "</article></main></body></html>";
    auto media_res = eng_res.value().extract_unified(
        media_html, "https://aliyun.example.com/doc", "cherry-md-v6",
        sentinel::article::ExtractOptions{true, true});
    EXPECT_TRUE(ctx, media_res.has_value());
    if (media_res) {
        EXPECT_TRUE(ctx, media_res.value().article.annotated_html.find("autoplay") == std::string::npos);
    }
}

}

int main() {
    sentinel::test::Context ctx;
    test_embedded_weights_and_file_parity(ctx);
    test_extraction_quality_and_json_contract(ctx);
    return sentinel::test::summarize(ctx, "test_cherry_engine");
}
