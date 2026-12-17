// Exposure compensation, seam policy, region renderer (shared by single/tile/ROI output) and memory planning.
#include <algorithm>
#include <climits>
#include <cstdio>
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include "core.hpp"

namespace pcb {

std::atomic<long> g_renderCalls{0};

static std::vector<cv::Point2f> toF(const std::vector<cv::Point2d>& p) {
  std::vector<cv::Point2f> f;
  for (auto& q : p) f.emplace_back(float(q.x), float(q.y));
  return f;
}

// ---------------------------------------------------------------------------- exposure gains
static bool sampleThumb(const MacroInfo& m, cv::Point2d p, cv::Vec3d& c) {
  if (p.x < 0.04 * m.width || p.x > 0.96 * m.width || p.y < 0.04 * m.height || p.y > 0.96 * m.height) return false;
  double u = p.x * m.thumbScale, v = p.y * m.thumbScale;
  int x0 = int(std::floor(u)), y0 = int(std::floor(v));
  if (x0 < 0 || y0 < 0 || x0 + 1 >= m.thumb.cols || y0 + 1 >= m.thumb.rows) return false;
  double fx = u - x0, fy = v - y0;
  for (int k = 0; k < 3; ++k) {
    double a = m.thumb.at<cv::Vec3b>(y0, x0)[k], b = m.thumb.at<cv::Vec3b>(y0, x0 + 1)[k];
    double d = m.thumb.at<cv::Vec3b>(y0 + 1, x0)[k], e = m.thumb.at<cv::Vec3b>(y0 + 1, x0 + 1)[k];
    c[k] = (a * (1 - fx) + b * fx) * (1 - fy) + (d * (1 - fx) + e * fx) * fy;
    if (c[k] < 8 || c[k] > 247) return false;  // ignore clipped pixels (glare, deep shadow)
  }
  return true;
}

std::vector<cv::Vec3d> computeGains(const std::vector<MacroInfo>& macros, const Placement& pl) {
  const int n = int(macros.size());
  std::vector<cv::Vec3d> gains(n, cv::Vec3d(1, 1, 1));
  struct Obs { int i, j; double w; cv::Vec3d d; };
  std::vector<Obs> obs;
  for (int i = 0; i < n; ++i) {
    if (!pl.placed[i]) continue;
    for (int j = i + 1; j < n; ++j) {
      if (!pl.placed[j] || (pl.bbox[i] & pl.bbox[j]).area() == 0) continue;
      auto fi = toF(footprint(pl.T[i], macros[i].width, macros[i].height));
      auto fj = toF(footprint(pl.T[j], macros[j].width, macros[j].height));
      std::vector<cv::Point2f> inter;
      double ov = cv::intersectConvexConvex(fi, fj, inter, true);
      if (ov < 0.04 * std::min(cv::contourArea(fi), cv::contourArea(fj)) || inter.size() < 3) continue;
      cv::Rect r = cv::boundingRect(inter);
      Aff Ti = inv(pl.T[i]), Tj = inv(pl.T[j]);
      cv::Vec3d si(0, 0, 0), sj(0, 0, 0);
      int cnt = 0;
      const int G = 40;
      for (int gy = 0; gy < G; ++gy)
        for (int gx = 0; gx < G; ++gx) {
          cv::Point2d c(r.x + (gx + 0.5) * r.width / G, r.y + (gy + 0.5) * r.height / G);
          if (cv::pointPolygonTest(inter, cv::Point2f(float(c.x), float(c.y)), false) < 0) continue;
          cv::Vec3d a, b;
          if (!sampleThumb(macros[i], apply(Ti, c), a) || !sampleThumb(macros[j], apply(Tj, c), b)) continue;
          si += a; sj += b; ++cnt;
        }
      if (cnt < 30) continue;
      cv::Vec3d d;
      for (int k = 0; k < 3; ++k) d[k] = std::log(sj[k] / si[k]);  // want u_i - u_j = ln m_j - ln m_i
      obs.push_back({i, j, std::min(cnt, 1600) / 800.0, d});
    }
  }
  if (obs.empty()) return gains;
  for (int ch = 0; ch < 3; ++ch) {
    cv::Mat A = cv::Mat::zeros(n, n, CV_64F), b = cv::Mat::zeros(n, 1, CV_64F);
    for (auto& o : obs) {
      A.at<double>(o.i, o.i) += o.w; A.at<double>(o.j, o.j) += o.w;
      A.at<double>(o.i, o.j) -= o.w; A.at<double>(o.j, o.i) -= o.w;
      b.at<double>(o.i) += o.w * o.d[ch]; b.at<double>(o.j) -= o.w * o.d[ch];
    }
    for (int i = 0; i < n; ++i) A.at<double>(i, i) += 0.05;  // pull towards gain 1 (fixes the gauge)
    cv::Mat u;
    cv::solve(A, b, u, cv::DECOMP_CHOLESKY);
    for (int i = 0; i < n; ++i) gains[i][ch] = std::exp(std::clamp(u.at<double>(i), -0.5, 0.5));
  }
  return gains;
}

// ---------------------------------------------------------------------------- seam policy
std::vector<HardSeam> computeHardSeams(const std::vector<MacroInfo>& macros, const Placement& pl,
                                       const std::vector<PairResult>& pairs, const AlignResult& al,
                                       const Options& o, std::vector<uint8_t>& hard) {
  const int n = int(macros.size());
  hard.assign(size_t(n) * n, 0);
  std::vector<HardSeam> out;
  for (int i = 0; i < n; ++i) {
    if (!pl.placed[i]) continue;
    for (int j = i + 1; j < n; ++j) {
      if (!pl.placed[j] || (pl.bbox[i] & pl.bbox[j]).area() == 0) continue;
      auto fi = toF(footprint(pl.T[i], macros[i].width, macros[i].height));
      auto fj = toF(footprint(pl.T[j], macros[j].width, macros[j].height));
      std::vector<cv::Point2f> inter;
      double ov = cv::intersectConvexConvex(fi, fj, inter, true);
      if (inter.size() < 3 || ov < 0.01 * std::min(cv::contourArea(fi), cv::contourArea(fj))) continue;
      const PairResult* e = nullptr;
      for (auto& p : pairs) if (p.accepted && ((p.a == i && p.b == j) || (p.a == j && p.b == i))) e = &p;
      std::string why;
      if (!e) why = "overlap without a verified match";
      else if (e->alignRms * o.scale > o.hardSeamPx) {
        char b[100]; std::snprintf(b, sizeof b, "alignment discrepancy %.2f output px", e->alignRms * o.scale); why = b;
      }
      if (why.empty()) continue;
      hard[size_t(i) * n + j] = hard[size_t(j) * n + i] = 1;
      out.push_back({i, j, why, cv::boundingRect(inter)});
    }
  }
  (void)al;
  return out;
}

RenderCtx makeRenderCtx(const std::vector<MacroInfo>& macros, const Placement& pl,
                        const std::vector<cv::Vec3d>& gains, const std::vector<uint8_t>& hard, const Options& o) {
  RenderCtx c;
  c.macros = &macros; c.n = int(macros.size());
  c.T = pl.T; c.bbox = pl.bbox; c.gain = gains; c.hard = hard; c.blendWidth = o.blendWidth;
  c.Tinv.resize(c.n); c.sEff.resize(c.n);
  for (int i = 0; i < c.n; ++i) {
    if (!pl.placed[i]) continue;
    c.idx.push_back(i);
    c.Tinv[i] = inv(pl.T[i]);
    c.sEff[i] = scaleOf(pl.T[i]);
  }
  return c;
}

// ---------------------------------------------------------------------------- region renderer
static const double kEdgeMargin = 2.5;  // source pixels near the border are never used (no fringes)

static void weightsFor(const RenderCtx& c, int i, const cv::Rect& r, cv::Mat& w) {
  const Aff& Ti = c.Tinv[i];
  const MacroInfo& m = (*c.macros)[i];
  const double W1 = m.width - 1, H1 = m.height - 1, s = c.sEff[i];
  w.create(r.size(), CV_32F);
  cv::parallel_for_(cv::Range(0, r.height), [&](const cv::Range& rg) {
    for (int y = rg.start; y < rg.end; ++y) {
      float* row = w.ptr<float>(y);
      double Y = r.y + y;
      for (int x = 0; x < r.width; ++x) {
        double X = r.x + x;  // absolute canvas coordinates: result is independent of the block/tile origin
        double sx = Ti(0, 0) * X + Ti(0, 1) * Y + Ti(0, 2), sy = Ti(1, 0) * X + Ti(1, 1) * Y + Ti(1, 2);
        double d = std::min(std::min(sx, sy), std::min(W1 - sx, H1 - sy)) - kEdgeMargin;
        row[x] = d > 0 ? float(d * s) : 0.f;  // distance to the image border in output px
      }
    }
  });
}

cv::Mat renderRegion(const RenderCtx& c, cv::Rect region, int margin) {
  g_renderCalls++;
  const cv::Rect ext(region.x - margin, region.y - margin, region.width + 2 * margin, region.height + 2 * margin);
  cv::Mat result = cv::Mat::zeros(region.size(), CV_8UC4);
  std::vector<int> cand;
  for (int i : c.idx) if ((c.bbox[i] & ext).area() > 0) cand.push_back(i);
  if (cand.empty()) return result;

  cv::Mat bestW(ext.size(), CV_32F, cv::Scalar(0)), bestI(ext.size(), CV_32S, cv::Scalar(-1));
  cv::Mat accum = cv::Mat::zeros(ext.size(), CV_32FC3), wsum = cv::Mat::zeros(ext.size(), CV_32F);
  const int BLK = 2048;
  const float B = float(std::max(1e-3, c.blendWidth));

  auto blocks = [&](const cv::Rect& r, auto&& fn) {
    for (int y = r.y; y < r.y + r.height; y += BLK)
      for (int x = r.x; x < r.x + r.width; x += BLK)
        fn(cv::Rect(x, y, std::min(BLK, r.x + r.width - x), std::min(BLK, r.y + r.height - y)));
  };

  // Pass A: per pixel, which image is the most "central" one (needs no pixel data at all)
  for (int i : cand) {
    blocks(c.bbox[i] & ext, [&](const cv::Rect& blk) {
      cv::Mat w;
      weightsFor(c, i, blk, w);
      for (int y = 0; y < blk.height; ++y) {
        const float* wr = w.ptr<float>(y);
        float* bw = bestW.ptr<float>(blk.y - ext.y + y) + (blk.x - ext.x);
        int* bi = bestI.ptr<int>(blk.y - ext.y + y) + (blk.x - ext.x);
        for (int x = 0; x < blk.width; ++x) if (wr[x] > bw[x]) { bw[x] = wr[x]; bi[x] = i; }
      }
    });
  }

  // Pass B: blend. Near a seam (|w_i - w_best| < B) images are cross-faded; pairs flagged "hard" use one source only.
  for (int i : cand) {
    cv::Rect r = c.bbox[i] & ext;
    bool used = false;
    blocks(r, [&](const cv::Rect& blk) {
      if (used) return;
      cv::Mat w;
      weightsFor(c, i, blk, w);
      for (int y = 0; y < blk.height && !used; ++y) {
        const float* wr = w.ptr<float>(y);
        const float* bw = bestW.ptr<float>(blk.y - ext.y + y) + (blk.x - ext.x);
        const int* bi = bestI.ptr<int>(blk.y - ext.y + y) + (blk.x - ext.x);
        for (int x = 0; x < blk.width; ++x) {
          if (wr[x] <= 0) continue;
          if (bi[x] == i || (!c.hard[size_t(i) * c.n + bi[x]] && bw[x] - wr[x] < B)) { used = true; break; }
        }
      }
    });
    if (!used) continue;

    const MacroInfo& m = (*c.macros)[i];
    cv::Mat src = loadColor(m.path);
    if (src.cols != m.width || src.rows != m.height) throw UserError("image changed on disk: " + m.path);
    double se = c.sEff[i];
    cv::Mat small = src;
    double fx = 1, fy = 1;
    if (se < 0.75) {  // pre-shrink to avoid aliasing when the output is much coarser than the macro
      double f = std::clamp(se * 1.5, 0.02, 1.0);
      cv::resize(src, small, cv::Size(std::max(2, int(std::lround(m.width * f))), std::max(2, int(std::lround(m.height * f)))), 0, 0, cv::INTER_AREA);
      fx = double(small.cols) / m.width; fy = double(small.rows) / m.height;
    }
    src.release();
    Aff S(1 / fx, 0, 0.5 / fx - 0.5, 0, 1 / fy, 0.5 / fy - 0.5);  // shrunk px -> original px
    int interp = se > 1.5 ? cv::INTER_CUBIC : cv::INTER_LINEAR;

    blocks(r, [&](const cv::Rect& blk) {
      cv::Mat w, dst;
      weightsFor(c, i, blk, w);
      // Sample with remap() using maps computed from ABSOLUTE canvas coordinates: warpAffine quantises
      // relative to the block origin, which would make tiles differ from the single-file result.
      Aff Minv = inv(mul(c.T[i], S));  // canvas px -> shrunk source px
      cv::Mat mx(blk.size(), CV_32F), my(blk.size(), CV_32F);
      cv::parallel_for_(cv::Range(0, blk.height), [&](const cv::Range& rg) {
        for (int y = rg.start; y < rg.end; ++y) {
          float* px = mx.ptr<float>(y); float* py = my.ptr<float>(y);
          double Y = blk.y + y;
          for (int x = 0; x < blk.width; ++x) {
            double X = blk.x + x;
            px[x] = float(Minv(0, 0) * X + Minv(0, 1) * Y + Minv(0, 2));
            py[x] = float(Minv(1, 0) * X + Minv(1, 1) * Y + Minv(1, 2));
          }
        }
      });
      cv::remap(small, dst, mx, my, interp, cv::BORDER_REPLICATE);
      const cv::Vec3d g = c.gain[i];
      cv::parallel_for_(cv::Range(0, blk.height), [&](const cv::Range& rg) {
        for (int y = rg.start; y < rg.end; ++y) {
          int gy = blk.y - ext.y + y, gx = blk.x - ext.x;
          const float* wr = w.ptr<float>(y);
          const cv::Vec3b* dr = dst.ptr<cv::Vec3b>(y);
          const float* bw = bestW.ptr<float>(gy) + gx;
          const int* bi = bestI.ptr<int>(gy) + gx;
          float* ac = accum.ptr<float>(gy) + 3 * gx;
          float* ws = wsum.ptr<float>(gy) + gx;
          for (int x = 0; x < blk.width; ++x) {
            if (wr[x] <= 0) continue;
            float f;
            if (bi[x] == i) f = 1.f;
            else {
              if (c.hard[size_t(i) * c.n + bi[x]]) continue;
              f = 1.f - (bw[x] - wr[x]) / B;
              if (f <= 0) continue;
            }
            ac[3 * x] += f * float(g[0]) * dr[x][0];
            ac[3 * x + 1] += f * float(g[1]) * dr[x][1];
            ac[3 * x + 2] += f * float(g[2]) * dr[x][2];
            ws[x] += f;
          }
        }
      });
    });
  }

  for (int y = 0; y < region.height; ++y) {
    int gy = y + margin;
    const float* ac = accum.ptr<float>(gy) + 3 * margin;
    const float* ws = wsum.ptr<float>(gy) + margin;
    cv::Vec4b* out = result.ptr<cv::Vec4b>(y);
    for (int x = 0; x < region.width; ++x) {
      if (ws[x] <= 0) continue;
      for (int k = 0; k < 3; ++k) out[x][k] = cv::saturate_cast<uchar>(ac[3 * x + k] / ws[x]);
      out[x][3] = 255;
    }
  }
  return result;
}

// ---------------------------------------------------------------------------- memory planning
static const double kBytesPerPx = 40.0;   // bestW 4 + bestI 4 + accum 12 + wsum 4 + BGRA 4 + PNG encoder ~4 + slack
static const double kSrcFactor = 3.5;     // decoded macro + pre-shrunk copy + warp temporaries
static const double kBlockBytes = 80e6;   // fixed 2048x2048 working blocks (maps, weights, warped pixels)

static double estBytes(double px, double largestSrc, double base) { return px * kBytesPerPx + largestSrc * kSrcFactor + kBlockBytes + base; }

OutputPlan planOutput(const Options& o, long long w, long long h, double largestSrc, double base) {
  OutputPlan p;
  const double MB = 1024.0 * 1024.0;
  const long long maxPx = INT_MAX / 12;     // float BGR accumulator must stay below 2^31 bytes
  const long long maxDim = 1 << 20;         // libpng / OpenCV image I/O dimension limit
  p.estSingleMB = estBytes(double(w) * h, largestSrc, base) / MB;
  int ts = o.tileSize;
  double tpx = double(std::min<long long>(w, ts + 2 * o.tileMargin)) * double(std::min<long long>(h, ts + 2 * o.tileMargin));
  p.estTileMB = estBytes(tpx, largestSrc, base) / MB;
  std::string why;
  char b[300];
  if (w > maxDim || h > maxDim) { std::snprintf(b, sizeof b, "image dimension %lldx%lld exceeds the PNG/OpenCV limit of %lld", w, h, maxDim); why = b; }
  else if (w * h > maxPx) { std::snprintf(b, sizeof b, "%lld pixels exceed the single-buffer limit of %lld pixels", w * h, maxPx); why = b; }
  else if (p.estSingleMB > o.maxMemoryMB) { std::snprintf(b, sizeof b, "estimated peak memory %.0f MB exceeds the limit of %.0f MB", p.estSingleMB, o.maxMemoryMB); why = b; }
  bool singleOk = why.empty();

  auto checkTiles = [&] {
    if (ts < 64) throw UserError("--tile-size must be >= 64");
    if (p.estTileMB > o.maxMemoryMB) {
      std::snprintf(b, sizeof b, "even one %dx%d tile needs ~%.0f MB, above the limit of %.0f MB; lower --tile-size or raise --max-memory-mb (resolution is never reduced automatically)", ts, ts, p.estTileMB, o.maxMemoryMB);
      throw MemoryLimitError(b);
    }
  };
  if (o.outputMode == "single") {
    if (!singleOk) {
      std::snprintf(b, sizeof b, "single-file output refused before allocating the canvas (%lldx%lld px): %s. Use --output-mode auto or --output-mode tiles.", w, h, why.c_str());
      throw MemoryLimitError(b);
    }
    p.mode = "single"; p.reason = "requested explicitly";
  } else if (o.outputMode == "tiles") {
    checkTiles(); p.mode = "tiles"; p.reason = "requested explicitly";
  } else if (o.outputMode == "auto") {
    if (singleOk) { p.mode = "single"; p.reason = "fits within limits (estimated " + std::to_string(int(p.estSingleMB)) + " MB <= " + std::to_string(int(o.maxMemoryMB)) + " MB)"; }
    else { checkTiles(); p.mode = "tiles"; p.reason = why; }
  } else throw UserError("--output-mode must be auto, single or tiles");
  return p;
}

}  // namespace pcb
