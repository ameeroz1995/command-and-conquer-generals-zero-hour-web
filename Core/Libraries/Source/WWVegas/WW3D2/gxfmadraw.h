// Web port (phase 11, FMA on the drawing side; paths lane): fused multiply-add (wasm relaxed SIMD,
// wasm_f32x4_relaxed_madd) for per-frame render maths only: the bone hierarchy's matrix products,
// animation decode's quaternion blend, CPU skinning's vertex transform.
//
// Fused rounding can differ from one machine to the next, so nothing that feeds the game may use it:
//  - it runs only while this thread is inside a draw scope (GxFmaDrawScope(true): W3DDisplay::draw on the
//    main thread; the draw-only bone / particle workers);
//  - the pristine bone cache the game logic reads (weapon / turret bones, ModelConditionInfo::validateCachedBones)
//    runs inside GxFmaDrawScope(false), so it is computed the plain way even when called during a draw;
//  - only gxfmadraw.cpp is compiled with -mrelaxed-simd -ffp-contract=off (CMake GX_WEB_RELAXED), so no other
//    code gets fused by the compiler.
// A module with relaxed SIMD in it fails validation where the browser lacks it (Safari), so the relaxed build is a
// second build per variant (rs/, mt/rs/); the page picks it with WebAssembly.validate on a tiny relaxed-SIMD
// module (web_shell.html). Switch fmaDraw: tenth word bit 6 (and it picks the rs/ build at page load).
#pragma once

class Matrix3D;
class Quaternion;
class Vector3;

#ifndef __EMSCRIPTEN__
// other platforms: no FMA path (gxfmadraw.cpp is a web source)
inline bool gxFmaOn() { return false; }
struct GxFmaDrawScope { explicit GxFmaDrawScope(bool) {} };
inline void gxFmaMul34(const Matrix3D &, const Matrix3D &, Matrix3D *) {}
inline void gxFmaFastSlerp(Quaternion &, const Quaternion &, const Quaternion &, float) {}
inline void gxFmaTransform(Vector3 *, const Vector3 *, const Matrix3D &, int) {}
#else
extern thread_local bool g_gxFmaDraw;	///< this thread is drawing (gxfmadraw.cpp)
extern const bool g_gxFmaBuild;			///< this module was built with relaxed SIMD
extern int GLES3_Page_Switches10();

/// FMA maths now: relaxed build, switch fmaDraw on, inside a draw scope on this thread
inline bool gxFmaOn() { return g_gxFmaBuild && g_gxFmaDraw && (GLES3_Page_Switches10() & 64) != 0; }

/// on: FMA allowed on this thread for the scope (drawing only); off: forbidden (game-facing results)
struct GxFmaDrawScope
{
	bool prev;
	explicit GxFmaDrawScope(bool on) : prev(g_gxFmaDraw) { g_gxFmaDraw = on; }
	~GxFmaDrawScope() { g_gxFmaDraw = prev; }
	GxFmaDrawScope(const GxFmaDrawScope &) = delete;
	GxFmaDrawScope &operator=(const GxFmaDrawScope &) = delete;
};

/// *out = A * B (3x4 affine, as Matrix3D::Multiply; out may be A or B)
void gxFmaMul34(const Matrix3D &A, const Matrix3D &B, Matrix3D *out);
/// Fast_Slerp with the final blend beta * p + alpha * q fused
void gxFmaFastSlerp(Quaternion &res, const Quaternion &p, const Quaternion &q, float alpha);
/// dst[i] = mtx * src[i] (as VectorProcessorClass::Transform)
void gxFmaTransform(Vector3 *dst, const Vector3 *src, const Matrix3D &mtx, int count);
#endif
