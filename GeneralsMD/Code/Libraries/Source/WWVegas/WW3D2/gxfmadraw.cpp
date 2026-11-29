// Web port (phase 11, FMA on the drawing side): see gxfmadraw.h for the rules.
// In the relaxed build (CMake GX_WEB_RELAXED) this file alone gets -mrelaxed-simd -ffp-contract=off: fused
// operations only where written below (wasm_f32x4_relaxed_madd). In the plain build these functions are the plain
// maths; gxFmaOn() is false there, so they are never called.
#include "Utility/CppMacros.h"	// first, as the precompiled header has it (this file skips it)
#include "always.h"
#include "gxfmadraw.h"
#include "matrix3d.h"
#include "quat.h"
#include "vector3.h"
#include "vp.h"
#include "wwmath.h"

#if defined(__EMSCRIPTEN__) && defined(__wasm_relaxed_simd__)
#include <wasm_simd128.h>
#define GX_FMA_RELAXED 1
#endif

thread_local bool g_gxFmaDraw = false;
#ifdef GX_FMA_RELAXED
const bool g_gxFmaBuild = true;
#else
const bool g_gxFmaBuild = false;
#endif

#ifdef GX_FMA_RELAXED
static inline v128_t gxLoadRow(const Vector4 &r) { return wasm_v128_load(&r.X); }
#endif

void gxFmaMul34(const Matrix3D &A, const Matrix3D &B, Matrix3D *out)
{
#ifdef GX_FMA_RELAXED
	const v128_t b0 = gxLoadRow(B[0]), b1 = gxLoadRow(B[1]), b2 = gxLoadRow(B[2]);
	const v128_t a0 = gxLoadRow(A[0]), a1 = gxLoadRow(A[1]), a2 = gxLoadRow(A[2]);
	const v128_t wOnly = wasm_i32x4_make(0, 0, 0, -1);
	v128_t r[3];
	const v128_t a[3] = { a0, a1, a2 };
	for (int i = 0; i < 3; ++i)
	{
		// row i: A[i].x * B0 + A[i].y * B1 + A[i].z * B2 + (0, 0, 0, A[i].w)
		v128_t v = wasm_v128_and(a[i], wOnly);
		v = wasm_f32x4_relaxed_madd(wasm_i32x4_shuffle(a[i], a[i], 0, 0, 0, 0), b0, v);
		v = wasm_f32x4_relaxed_madd(wasm_i32x4_shuffle(a[i], a[i], 1, 1, 1, 1), b1, v);
		v = wasm_f32x4_relaxed_madd(wasm_i32x4_shuffle(a[i], a[i], 2, 2, 2, 2), b2, v);
		r[i] = v;
	}
	wasm_v128_store(&(*out)[0].X, r[0]);
	wasm_v128_store(&(*out)[1].X, r[1]);
	wasm_v128_store(&(*out)[2].X, r[2]);
#else
	Matrix3D::Multiply(A, B, out);
#endif
}

void gxFmaFastSlerp(Quaternion &res, const Quaternion &p, const Quaternion &q, float alpha)
{
#ifdef GX_FMA_RELAXED
	// the weights as Fast_Slerp (quat.cpp) computes them, then one fused blend
	float beta;
	float cos_t = p.X * q.X + p.Y * q.Y + p.Z * q.Z + p.W * q.W;
	bool qflip = false;
	if (cos_t < 0.0f) { cos_t = -cos_t; qflip = true; }
	if (1.0f - cos_t < WWMATH_EPSILON * WWMATH_EPSILON)
		beta = 1.0f - alpha;
	else
	{
		const float theta = WWMath::Fast_Acos(cos_t);
		const float oo_sin_t = 1.0f / WWMath::Fast_Sin(theta);
		beta = WWMath::Fast_Sin(theta - alpha * theta) * oo_sin_t;
		alpha = WWMath::Fast_Sin(alpha * theta) * oo_sin_t;
	}
	if (qflip)
		alpha = -alpha;
	const v128_t P = wasm_v128_load(&p.X), Q = wasm_v128_load(&q.X);
	wasm_v128_store(&res.X, wasm_f32x4_relaxed_madd(wasm_f32x4_splat(beta), P, wasm_f32x4_mul(wasm_f32x4_splat(alpha), Q)));
#else
	Fast_Slerp(res, p, q, alpha);
#endif
}

void gxFmaTransform(Vector3 *dst, const Vector3 *src, const Matrix3D &mtx, int count)
{
#ifdef GX_FMA_RELAXED
	// the matrix's columns (x, y, z and the translation), each as (row0, row1, row2, 0)
	const v128_t R0 = gxLoadRow(mtx[0]), R1 = gxLoadRow(mtx[1]), R2 = gxLoadRow(mtx[2]), Z = wasm_f32x4_splat(0.0f);
	const v128_t t0 = wasm_i32x4_shuffle(R0, R1, 0, 4, 1, 5), t1 = wasm_i32x4_shuffle(R2, Z, 0, 4, 1, 5);
	const v128_t t2 = wasm_i32x4_shuffle(R0, R1, 2, 6, 3, 7), t3 = wasm_i32x4_shuffle(R2, Z, 2, 6, 3, 7);
	const v128_t c0 = wasm_i32x4_shuffle(t0, t1, 0, 1, 4, 5), c1 = wasm_i32x4_shuffle(t0, t1, 2, 3, 6, 7);
	const v128_t c2 = wasm_i32x4_shuffle(t2, t3, 0, 1, 4, 5), c3 = wasm_i32x4_shuffle(t2, t3, 2, 3, 6, 7);
	for (int i = 0; i < count; ++i)
	{
		const float x = src[i].X, y = src[i].Y, z = src[i].Z;	// read before the store (dst may be src)
		v128_t v = wasm_f32x4_relaxed_madd(wasm_f32x4_splat(x), c0, c3);
		v = wasm_f32x4_relaxed_madd(wasm_f32x4_splat(y), c1, v);
		v = wasm_f32x4_relaxed_madd(wasm_f32x4_splat(z), c2, v);
		wasm_v128_store64_lane(&dst[i].X, v, 0);
		wasm_v128_store32_lane(&dst[i].Z, v, 2);
	}
#else
	VectorProcessorClass::Transform(dst, src, mtx, count);
#endif
}
