// =============================================================================
//  MatrixMath.hpp — ChromaTri Matrix
//
//  Pure-header 3x3 linear algebra + "equilateral triangle -> white-normalised
//  matrix" solver.  No OFX / Metal / Resolve dependency: this file is shared by
//  the plugin, the overlay interact and the standalone unit tests.
//
//  Everything here is double precision.  The plugin casts the resulting matrix
//  to float once, when it hands it to the GPU/CPU pixel kernel.
//
//  Mathematical contract (see HANDOFF_ChromaTriMatrix_OFX.md §3):
//    * reference vertices   vR = (√3/2, -1/2), vG = (0, 1), vB = (-√3/2, -1/2)
//    * white point          w  = (0, 0)
//    * reference matrix     V0 = [ x_R x_G x_B ; y_R y_G y_B ; 1 1 1 ]
//                           V0 * [1 1 1]^T = [0 0 3]^T
//    * weights              s' = V'raw^-1 * [0 0 3]^T
//    * columns              V' = V'raw * diag(s')
//    * Target mode          T  = V0^-1 * V'
//    * Source mode          T  = V'^-1 * V0
//
//  Both modes therefore satisfy  T * [1 1 1]^T = [1 1 1]^T  exactly, i.e. every
//  row sums to 1.0 — neutral grey and white balance are untouched.  This is the
//  same invariant as Resolve's RGB Mixer "Preserve Luminance".
// =============================================================================
#ifndef CHROMATRI_MATRIX_MATH_HPP
#define CHROMATRI_MATRIX_MATH_HPP

#include <cmath>
#include <cstdio>
#include <string>

namespace ctm {

// -----------------------------------------------------------------------------
// constants
// -----------------------------------------------------------------------------
constexpr double kSqrt3Over2 = 0.86602540378443864676372317075294; // sqrt(3)/2

/// A vertex must not collapse onto the white point: V'raw^-1 * [0,0,3] is the
/// barycentric weight of each primary; below this threshold the triangle is
/// considered degenerate (white point effectively outside / inverted).
constexpr double kMinWeight = 0.05;
/// |det(V'raw)| below this is treated as singular.
constexpr double kMinDet = 1e-4;
/// Guard for "is the triangle untouched" tests.
constexpr double kVertexEpsilon = 1e-6;

// -----------------------------------------------------------------------------
// small POD types
// -----------------------------------------------------------------------------
struct Vec2 {
    double x = 0.0;
    double y = 0.0;
};

struct Mat3 {
    double m[3][3] = {{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}};

    double* operator[](int r) { return m[r]; }
    const double* operator[](int r) const { return m[r]; }
};

enum class TriangleMode {
    Target = 0, // creative: map reference triangle onto the edited one
    Source = 1, // inverse:   map the edited triangle back onto the reference
};

enum class SolveStatus {
    Ok = 0,
    Singular,     // |det(V'raw)| too small
    Degenerate,   // one of the solved weights < kMinWeight (white outside)
    Flipped,      // det(V'raw) <= 0, i.e. clockwise / mirrored triangle
    NonFinite,    // NaN / Inf input or output
};

inline const char* solveStatusName(SolveStatus s)
{
    switch (s) {
    case SolveStatus::Ok:         return "Ok";
    case SolveStatus::Singular:   return "Singular";
    case SolveStatus::Degenerate: return "Degenerate";
    case SolveStatus::Flipped:    return "Flipped";
    case SolveStatus::NonFinite:  return "NonFinite";
    }
    return "Unknown";
}

// -----------------------------------------------------------------------------
// basic linear algebra
// -----------------------------------------------------------------------------
inline Mat3 mat3Identity()
{
    return Mat3{};
}

inline bool mat3IsFinite(const Mat3& a)
{
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (!std::isfinite(a[i][j]))
                return false;
    return true;
}

inline Mat3 mat3Mul(const Mat3& a, const Mat3& b)
{
    Mat3 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            double sum = 0.0;
            for (int k = 0; k < 3; ++k)
                sum += a[i][k] * b[k][j];
            r[i][j] = sum;
        }
    return r;
}

inline void mat3MulVec(const Mat3& a, const double v[3], double out[3])
{
    for (int i = 0; i < 3; ++i)
        out[i] = a[i][0] * v[0] + a[i][1] * v[1] + a[i][2] * v[2];
}

inline double mat3Det(const Mat3& a)
{
    return a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1])
         - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0])
         + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
}

/// Cofactor based inverse.  Returns false (and leaves `out` as identity) when
/// the matrix is singular or non finite.
inline bool mat3Inverse(const Mat3& a, Mat3& out)
{
    const double det = mat3Det(a);
    if (!std::isfinite(det) || std::fabs(det) < 1e-15) {
        out = Mat3{};
        return false;
    }
    const double invDet = 1.0 / det;

    out[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) * invDet;
    out[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * invDet;
    out[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * invDet;
    out[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) * invDet;
    out[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * invDet;
    out[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * invDet;
    out[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) * invDet;
    out[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * invDet;
    out[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * invDet;

    return mat3IsFinite(out);
}

// -----------------------------------------------------------------------------
// reference geometry
// -----------------------------------------------------------------------------
inline void referenceVertices(Vec2 v[3])
{
    // R lower-right, G top, B lower-left — counter clockwise.
    v[0] = Vec2{ kSqrt3Over2, -0.5};
    v[1] = Vec2{ 0.0,         1.0};
    v[2] = Vec2{-kSqrt3Over2, -0.5};
}

/// Column layout: column j is vertex j, third row is homogeneous 1.
inline Mat3 vertexMatrix(const Vec2 v[3])
{
    Mat3 V;
    for (int j = 0; j < 3; ++j) {
        V[0][j] = v[j].x;
        V[1][j] = v[j].y;
        V[2][j] = 1.0;
    }
    return V;
}

/// V0^-1, cached (it never changes).
inline const Mat3& referenceMatrixInverse()
{
    static const Mat3 inv = [] {
        Vec2 v[3];
        referenceVertices(v);
        const Mat3 V = vertexMatrix(v);
        Mat3 out;
        if (!mat3Inverse(V, out))
            out = Mat3{}; // mathematically impossible; identity as fallback
        return out;
    }();
    return inv;
}

// -----------------------------------------------------------------------------
// triangle -> matrix
// -----------------------------------------------------------------------------
struct TriangleSolution {
    SolveStatus status = SolveStatus::Ok;
    Mat3        T;          // valid only when status == Ok
    double      weights[3] = {1.0, 1.0, 1.0};
    double      det = 0.0;

    bool ok() const { return status == SolveStatus::Ok; }
};

/// Solve V'raw * s = [0, 0, 3]^T (Cramer) and validate the triangle.
/// `T` is left untouched on failure so callers can keep their last good value.
inline TriangleSolution solveTriangle(const Vec2 v[3], TriangleMode mode)
{
    TriangleSolution res;

    for (int k = 0; k < 3; ++k) {
        if (!std::isfinite(v[k].x) || !std::isfinite(v[k].y)) {
            res.status = SolveStatus::NonFinite;
            return res;
        }
    }

    const Mat3 Vraw = vertexMatrix(v);
    const double det = mat3Det(Vraw);
    res.det = det;

    if (!std::isfinite(det) || std::fabs(det) < kMinDet) {
        res.status = SolveStatus::Singular;
        return res;
    }
    if (det <= 0.0) {
        res.status = SolveStatus::Flipped;
        return res;
    }

    // Cramer's rule for Vraw * s = [0, 0, 3]^T
    Mat3 A = Vraw;
    const double rhs[3] = {0.0, 0.0, 3.0};
    double s[3];
    for (int c = 0; c < 3; ++c) {
        Mat3 Ac = A;
        for (int r = 0; r < 3; ++r)
            Ac[r][c] = rhs[r];
        s[c] = mat3Det(Ac) / det;
    }

    for (int c = 0; c < 3; ++c) {
        if (!std::isfinite(s[c])) {
            res.status = SolveStatus::NonFinite;
            return res;
        }
        if (s[c] < kMinWeight) {
            res.status = SolveStatus::Degenerate;
            return res;
        }
        res.weights[c] = s[c];
    }

    // V' = Vraw * diag(s)
    Mat3 Vp = Vraw;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            Vp[r][c] = Vraw[r][c] * s[c];

    Mat3 T;
    if (mode == TriangleMode::Target) {
        // T = V0^-1 * V'
        T = mat3Mul(referenceMatrixInverse(), Vp);
    } else {
        // T = V'^-1 * V0
        Mat3 VpInv;
        if (!mat3Inverse(Vp, VpInv)) {
            res.status = SolveStatus::Singular;
            return res;
        }
        Vec2 ref[3];
        referenceVertices(ref);
        const Mat3 V0 = vertexMatrix(ref);
        T = mat3Mul(VpInv, V0);
    }

    if (!mat3IsFinite(T)) {
        res.status = SolveStatus::NonFinite;
        return res;
    }

    res.T      = T;
    res.status = SolveStatus::Ok;
    return res;
}

/// Convenience wrapper returning the identity matrix when the triangle is
/// illegal (defensive bottom-of-the-stack behaviour used by render paths).
inline Mat3 solveTriangleSafe(const Vec2 v[3], TriangleMode mode, SolveStatus* statusOut = nullptr)
{
    const TriangleSolution sol = solveTriangle(v, mode);
    if (statusOut)
        *statusOut = sol.status;
    return sol.ok() ? sol.T : Mat3{};
}

/// Backwards compatibility helper: true when all three vertices match the
/// reference triangle within `kVertexEpsilon`.
inline bool isReferenceTriangle(const Vec2 v[3])
{
    Vec2 ref[3];
    referenceVertices(ref);
    for (int k = 0; k < 3; ++k) {
        const double dx = v[k].x - ref[k].x;
        const double dy = v[k].y - ref[k].y;
        if (std::sqrt(dx * dx + dy * dy) > kVertexEpsilon)
            return false;
    }
    return true;
}

// -----------------------------------------------------------------------------
// Strict Luma Lock  (pure 3x3, CIE Y preserving)
//
//   dy^T   = y0^T * T - y0^T
//   T_lp   = T - 1 * dy^T
//
//   T_lp * [1 1 1]^T = [1 1 1]^T   (row sums stay 1 -> neutral grey safe)
//   y0^T * T_lp      = y0^T         (every pixel's CIE Y is preserved)
// -----------------------------------------------------------------------------
inline Mat3 applyStrictLumaLock(const Mat3& T, const double y0[3])
{
    double dy[3];
    for (int j = 0; j < 3; ++j)
        dy[j] = y0[0] * T[0][j] + y0[1] * T[1][j] + y0[2] * T[2][j] - y0[j];

    Mat3 out = T;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            out[i][j] = T[i][j] - dy[j];
    return out;
}

// -----------------------------------------------------------------------------
// Global mix:  (1 - m) * I + m * T
// -----------------------------------------------------------------------------
inline Mat3 applyMix(const Mat3& T, double mix)
{
    Mat3 out;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            out[i][j] = (i == j ? 1.0 : 0.0) * (1.0 - mix) + mix * T[i][j];
    return out;
}

// -----------------------------------------------------------------------------
// interactive dragging guard
//
// When the user drags a vertex into an illegal configuration we must not jump
// the UI: binary-search the interpolation factor t in [0,1] towards the newly
// requested position and keep the largest valid t.  This guarantees
//   * the vertex follows the pointer as closely as possible,
//   * det(V'raw) > 0 (no mirroring),
//   * every weight >= kMinWeight (white point stays inside the triangle).
// -----------------------------------------------------------------------------
inline double clampDraggedVertex(const Vec2 previous[3], const Vec2 requested[3],
                                 int draggedIndex, Vec2 out[3])
{
    // fast path
    {
        TriangleSolution sol = solveTriangle(requested, TriangleMode::Target);
        if (sol.ok()) {
            for (int k = 0; k < 3; ++k)
                out[k] = requested[k];
            return 1.0;
        }
    }

    double lo = 0.0; // previous  (expected valid)
    double hi = 1.0; // requested (invalid)
    Vec2 candidate[3];

    for (int iter = 0; iter < 24; ++iter) {
        const double mid = 0.5 * (lo + hi);
        for (int k = 0; k < 3; ++k) {
            if (k == draggedIndex) {
                candidate[k].x = previous[k].x + (requested[k].x - previous[k].x) * mid;
                candidate[k].y = previous[k].y + (requested[k].y - previous[k].y) * mid;
            } else {
                candidate[k] = requested[k];
            }
        }
        TriangleSolution sol = solveTriangle(candidate, TriangleMode::Target);
        if (sol.ok())
            lo = mid;
        else
            hi = mid;
    }

    for (int k = 0; k < 3; ++k) {
        if (k == draggedIndex) {
            out[k].x = previous[k].x + (requested[k].x - previous[k].x) * lo;
            out[k].y = previous[k].y + (requested[k].y - previous[k].y) * lo;
        } else {
            out[k] = requested[k];
        }
    }
    return lo;
}

// -----------------------------------------------------------------------------
// helpers
// -----------------------------------------------------------------------------
inline bool matrixIsIdentity(const Mat3& T, double eps = 1e-6)
{
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            const double want = (i == j) ? 1.0 : 0.0;
            if (std::fabs(T[i][j] - want) > eps)
                return false;
        }
    return true;
}

/// Human readable 3-line matrix, e.g. for the Inspector read-out parameter:
///   R: 1.000000  0.000000  0.000000
inline std::string formatMatrix(const Mat3& T)
{
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "R: %8.5f %8.5f %8.5f\nG: %8.5f %8.5f %8.5f\nB: %8.5f %8.5f %8.5f",
                  T[0][0], T[0][1], T[0][2],
                  T[1][0], T[1][1], T[1][2],
                  T[2][0], T[2][1], T[2][2]);
    return std::string(buf);
}

} // namespace ctm

#endif // CHROMATRI_MATRIX_MATH_HPP
