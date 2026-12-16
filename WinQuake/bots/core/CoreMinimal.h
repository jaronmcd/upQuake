/*
Copyright (C) 2026 the upQuake developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// The core library the bots are written in: numeric types, math, vectors
// and boxes, containers, strings and smart pointers, built on the C++
// standard library.  Only what the bots use, with the meaning they expect
// where it differs from the obvious one (FString compares without case; a
// heap's top is the least by its predicate; and so on).

#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cmath>
#include <cfloat>
#include <climits>
#include <cctype>
#include <string>
#include <vector>
#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <limits>
#include <type_traits>
#include <initializer_list>
#include <atomic>
#include <mutex>
#include <future>
#include <chrono>
#include <thread>
#include <condition_variable>

typedef int8_t		int8;
typedef uint8_t		uint8;
typedef int16_t		int16;
typedef uint16_t	uint16;
typedef int32_t		int32;
typedef uint32_t	uint32;
typedef int64_t		int64;
typedef uint64_t	uint64;
typedef char		TCHAR;
typedef char		ANSICHAR;
typedef char		UTF8CHAR;
typedef size_t		SIZE_T;

#define TEXT(x)		x
#define FORCEINLINE	inline
#define FORCENOINLINE
#define INDEX_NONE	(-1)
#define LINE_TERMINATOR	"\n"
#define WITH_DEV_AUTOMATION_TESTS	0
#define WITH_EDITOR	0
#define UE_BUILD_SHIPPING	0
#define LIKELY(x)	(x)
#define UE_ARRAY_COUNT(a)	(sizeof (a) / sizeof ((a)[0]))
#define UNLIKELY(x)	(x)

#define MAX_int8	((int8)0x7f)
#define MAX_uint8	((uint8)0xff)
#define MAX_int16	((int16)0x7fff)
#define MAX_uint16	((uint16)0xffff)
#define MAX_int32	((int32)0x7fffffff)
#define MIN_int32	((int32)0x80000000)
#define MAX_uint32	((uint32)0xffffffff)
#define MAX_int64	((int64)0x7fffffffffffffffLL)
#define MIN_int64	((int64)0x8000000000000000LL)
#define MAX_uint64	((uint64)0xffffffffffffffffULL)
#define MAX_flt		(3.402823466e+38F)
#define MAX_dbl		(1.7976931348623158e+308)

#define UE_PI				(3.1415926535897932f)
#define UE_DOUBLE_PI		(3.141592653589793238462643383279502884197169399)
#define UE_HALF_PI			(1.57079632679489661923f)
#define UE_TWO_PI			(6.28318530717958647692f)
#define UE_SMALL_NUMBER		(1.e-8f)
#define UE_KINDA_SMALL_NUMBER	(1.e-4f)
#define UE_BIG_NUMBER		(3.4e+38f)
#define UE_DOUBLE_SMALL_NUMBER	(1.e-8)
#define UE_DOUBLE_KINDA_SMALL_NUMBER	(1.e-4)
#ifndef PI
#define PI					UE_PI
#endif
#define HALF_PI				UE_HALF_PI
#define SMALL_NUMBER		UE_SMALL_NUMBER
#define KINDA_SMALL_NUMBER	UE_KINDA_SMALL_NUMBER
#define BIG_NUMBER			UE_BIG_NUMBER

// assertions: the bots check their own state and report errors; their
// assertions are only for a development build, so here they do nothing
#define check(x)			((void)0)
#define checkSlow(x)		((void)0)
#define checkf(x, ...)		((void)0)
#define checkNoEntry()		((void)0)
#define verify(x)			((void)(x))
#define verifyf(x, ...)		((void)(x))
#define ensure(x)			(!!(x))
#define ensureMsgf(x, ...)	(!!(x))
#define ensureAlways(x)		(!!(x))
#define ensureAlwaysMsgf(x, ...)	(!!(x))
#define UE_ASSUME(x)		((void)0)
#define TRACE_CPUPROFILER_EVENT_SCOPE(x)
#define TRACE_CPUPROFILER_EVENT_SCOPE_STR(x)
#define QUICK_SCOPE_CYCLE_COUNTER(x)
#define SCOPE_CYCLE_COUNTER(x)

enum EForceInit { ForceInit, ForceInitToZero };
enum ENoInit { NoInit };
namespace ESearchCase { enum Type { CaseSensitive, IgnoreCase }; }
namespace ESearchDir { enum Type { FromStart, FromEnd }; }
enum class EAllowShrinking : uint8 { No, Yes, Default = Yes };

template <typename T> inline T&& MoveTemp (T& v) { return static_cast<T&&>(v); }
template <typename T> inline T&& MoveTemp (T&& v) { return static_cast<T&&>(v); }
template <typename T> inline T CopyTemp (const T& v) { return v; }
template <typename T> inline T&& Forward (std::remove_reference_t<T>& v) { return static_cast<T&&>(v); }
template <typename T> inline T&& Forward (std::remove_reference_t<T>&& v) { return static_cast<T&&>(v); }
template <typename T> inline void Swap (T& a, T& b) { std::swap (a, b); }
template <typename T, typename U> inline T Exchange (T& a, U&& b) { T old = std::move (a); a = std::forward<U> (b); return old; }

#define ENUM_CLASS_FLAGS(E) \
	inline constexpr E operator| (E a, E b) { return (E)((std::underlying_type_t<E>)a | (std::underlying_type_t<E>)b); } \
	inline constexpr E operator& (E a, E b) { return (E)((std::underlying_type_t<E>)a & (std::underlying_type_t<E>)b); } \
	inline constexpr E operator^ (E a, E b) { return (E)((std::underlying_type_t<E>)a ^ (std::underlying_type_t<E>)b); } \
	inline constexpr E operator~ (E a) { return (E)~(std::underlying_type_t<E>)a; } \
	inline E& operator|= (E& a, E b) { return a = a | b; } \
	inline E& operator&= (E& a, E b) { return a = a & b; } \
	inline E& operator^= (E& a, E b) { return a = a ^ b; } \
	inline constexpr bool operator! (E a) { return !(std::underlying_type_t<E>)a; }
template <typename E> inline constexpr bool EnumHasAnyFlags (E a, E b) { return ((std::underlying_type_t<E>)a & (std::underlying_type_t<E>)b) != 0; }
template <typename E> inline constexpr bool EnumHasAllFlags (E a, E b) { return ((std::underlying_type_t<E>)a & (std::underlying_type_t<E>)b) == (std::underlying_type_t<E>)b; }

template <typename T> struct TNumericLimits
{
	static constexpr T Min () { return std::numeric_limits<T>::min (); }
	static constexpr T Max () { return std::numeric_limits<T>::max (); }
	static constexpr T Lowest () { return std::numeric_limits<T>::lowest (); }
};

// a scope's end runs the block: ON_SCOPE_EXIT { ... };
template <typename F> struct TScopeExit { F f; ~TScopeExit () { f (); } };
struct FScopeExitMaker { template <typename F> TScopeExit<F> operator+ (F&& f) { return TScopeExit<F>{std::forward<F> (f)}; } };
#define UE_SCOPE_EXIT_CAT2(a, b) a##b
#define UE_SCOPE_EXIT_CAT(a, b) UE_SCOPE_EXIT_CAT2 (a, b)
#define ON_SCOPE_EXIT const auto UE_SCOPE_EXIT_CAT (ScopeExit_, __LINE__) = FScopeExitMaker () + [&] ()

/*
==============================================================================

MATH

==============================================================================
*/

struct FMath
{
	template <typename T> static constexpr T Abs (T a) { return a < (T)0 ? -a : a; }
	template <typename A, typename B> static constexpr std::common_type_t<A, B> Max (A a, B b) { return a >= b ? a : b; }
	template <typename A, typename B> static constexpr std::common_type_t<A, B> Min (A a, B b) { return a <= b ? a : b; }
	template <typename T> static constexpr T Max3 (T a, T b, T c) { return Max (Max (a, b), c); }
	template <typename T> static constexpr T Min3 (T a, T b, T c) { return Min (Min (a, b), c); }
	template <typename T, typename L, typename H> static constexpr T Clamp (T x, L lo, H hi) { return x < (T)lo ? (T)lo : x < (T)hi ? x : (T)hi; }
	template <typename T> static constexpr T Square (T a) { return a * a; }
	template <typename T> static constexpr T Cube (T a) { return a * a * a; }
	template <typename T> static constexpr T Sign (T a) { return a > (T)0 ? (T)1 : a < (T)0 ? (T)-1 : (T)0; }
	template <typename T, typename U> static T Lerp (const T& a, const T& b, const U& alpha) { return (T)(a + (b - a) * alpha); }

	static float Sqrt (float a) { return std::sqrt (a); }
	static double Sqrt (double a) { return std::sqrt (a); }
	static float InvSqrt (float a) { return 1.f / std::sqrt (a); }
	static double InvSqrt (double a) { return 1.0 / std::sqrt (a); }
	static float Sin (float a) { return std::sin (a); }
	static double Sin (double a) { return std::sin (a); }
	static float Cos (float a) { return std::cos (a); }
	static double Cos (double a) { return std::cos (a); }
	static float Tan (float a) { return std::tan (a); }
	static double Tan (double a) { return std::tan (a); }
	static float Acos (float a) { return std::acos (Clamp (a, -1.f, 1.f)); }
	static double Acos (double a) { return std::acos (Clamp (a, -1.0, 1.0)); }
	static float Asin (float a) { return std::asin (Clamp (a, -1.f, 1.f)); }
	static double Asin (double a) { return std::asin (Clamp (a, -1.0, 1.0)); }
	static float Atan (float a) { return std::atan (a); }
	static double Atan (double a) { return std::atan (a); }
	static float Atan2 (float y, float x) { return std::atan2 (y, x); }
	static double Atan2 (double y, double x) { return std::atan2 (y, x); }
	static void SinCos (float* s, float* c, float a) { *s = std::sin (a); *c = std::cos (a); }
	static void SinCos (double* s, double* c, double a) { *s = std::sin (a); *c = std::cos (a); }
	static float Exp (float a) { return std::exp (a); }
	static double Exp (double a) { return std::exp (a); }
	static float Loge (float a) { return std::log (a); }
	static double Loge (double a) { return std::log (a); }
	static float Pow (float a, float b) { return std::pow (a, b); }
	static double Pow (double a, double b) { return std::pow (a, b); }
	static float Fmod (float a, float b) { return std::fmod (a, b); }
	static double Fmod (double a, double b) { return std::fmod (a, b); }
	template <typename T> static bool IsFinite (T a) { return std::isfinite (a); }
	template <typename T> static bool IsNaN (T a) { return std::isnan (a); }

	static int32 TruncToInt (double a) { return (int32)a; }
	static int64 TruncToInt64 (double a) { return (int64)a; }
	static float TruncToFloat (float a) { return std::trunc (a); }
	static double TruncToDouble (double a) { return std::trunc (a); }
	static int32 FloorToInt (double a) { return (int32)std::floor (a); }
	static int64 FloorToInt64 (double a) { return (int64)std::floor (a); }
	static float FloorToFloat (float a) { return std::floor (a); }
	static double FloorToFloat (double a) { return std::floor (a); }
	static double FloorToDouble (double a) { return std::floor (a); }
	static int32 CeilToInt (double a) { return (int32)std::ceil (a); }
	static int32 CeilToInt32 (double a) { return (int32)std::ceil (a); }
	static int32 FloorToInt32 (double a) { return (int32)std::floor (a); }
	static int32 RoundToInt32 (double a) { return FloorToInt (a + 0.5); }
	static int32 TruncToInt32 (double a) { return (int32)a; }
	static float CeilToFloat (float a) { return std::ceil (a); }
	static double CeilToFloat (double a) { return std::ceil (a); }
	static double CeilToDouble (double a) { return std::ceil (a); }
	static int32 RoundToInt (double a) { return FloorToInt (a + 0.5); }
	static int64 RoundToInt64 (double a) { return FloorToInt64 (a + 0.5); }
	static float RoundToFloat (float a) { return std::floor (a + 0.5f); }
	static double RoundToDouble (double a) { return std::floor (a + 0.5); }
	static float Frac (float a) { return a - std::floor (a); }
	static double Frac (double a) { return a - std::floor (a); }
	static constexpr int32 DivideAndRoundUp (int32 a, int32 b) { return (a + b - 1) / b; }
	template <typename T> static constexpr bool IsPowerOfTwo (T a) { return a > 0 && (a & (a - 1)) == 0; }

	template <typename T> static constexpr auto RadiansToDegrees (T a) { return a * (T)(180.0 / UE_DOUBLE_PI); }
	template <typename T> static constexpr auto DegreesToRadians (T a) { return a * (T)(UE_DOUBLE_PI / 180.0); }
	template <typename T> static T UnwindDegrees (T a) { while (a > (T)180) a -= (T)360; while (a < (T)-180) a += (T)360; return a; }
	template <typename T> static T UnwindRadians (T a) { while (a > (T)UE_DOUBLE_PI) a -= (T)(2 * UE_DOUBLE_PI); while (a < (T)-UE_DOUBLE_PI) a += (T)(2 * UE_DOUBLE_PI); return a; }
	template <typename T, typename U> static auto FindDeltaAngleDegrees (T a1, U a2)
	{
		auto d = a2 - a1;
		if (d > 180) d -= 360;
		else if (d < -180) d += 360;
		return d;
	}
	static float ClampAxis (float a) { a = std::fmod (a, 360.f); if (a < 0.f) a += 360.f; return a; }
	static float FixedTurn (float current, float desired, float rate)
	{
		if (rate == 0.f) return ClampAxis (current);
		if (rate >= 360.f) return ClampAxis (desired);
		float result = ClampAxis (current);
		current = result;
		desired = ClampAxis (desired);
		if (current > desired)
		{
			if (current - desired < 180.f) result -= Min (current - desired, Abs (rate));
			else result += Min (desired + 360.f - current, Abs (rate));
		}
		else
		{
			if (desired - current < 180.f) result += Min (desired - current, Abs (rate));
			else result -= Min (current + 360.f - desired, Abs (rate));
		}
		return ClampAxis (result);
	}
	template <typename T, typename U> static bool IsNearlyEqual (T a, U b, double tol = UE_SMALL_NUMBER) { return std::fabs ((double)a - (double)b) <= tol; }
	template <typename T> static bool IsNearlyZero (T a, double tol = UE_SMALL_NUMBER) { return std::fabs ((double)a) <= tol; }
	template <typename T> static T GetMappedRangeValueClamped (T ilo, T ihi, T olo, T ohi, T v)
	{
		T a = ihi == ilo ? (T)0 : Clamp ((v - ilo) / (ihi - ilo), (T)0, (T)1);
		return olo + (ohi - olo) * a;
	}
	template <typename T> static T InterpTo (T cur, T target, T dt, T speed)
	{
		if (speed <= 0) return target;
		T d = target - cur;
		if (d * d < (T)1e-8) return target;
		return cur + d * Clamp (dt * speed, (T)0, (T)1);
	}
	static int32 Rand () { return std::rand () & 0x7fff; }
	static void RandInit (int32 seed) { std::srand ((unsigned)seed); }
	static float FRand () { return (float)(std::rand () & 0x7fff) / 32768.f; }
	static int32 RandHelper (int32 a) { return a > 0 ? Min (TruncToInt (FRand () * (float)a), a - 1) : 0; }
	static int32 RandRange (int32 lo, int32 hi) { return lo + RandHelper (hi - lo + 1); }
	static float FRandRange (float lo, float hi) { return lo + (hi - lo) * FRand (); }
	static bool RandBool () { return (std::rand () & 1) != 0; }
};

struct FRotator;

struct FVector
{
	double X, Y, Z;

	static const FVector ZeroVector;
	static const FVector OneVector;
	static const FVector UpVector;
	static const FVector DownVector;
	static const FVector ForwardVector;
	static const FVector BackwardVector;
	static const FVector RightVector;
	static const FVector LeftVector;

	FVector () : X (0), Y (0), Z (0) {}
	explicit FVector (EForceInit) : X (0), Y (0), Z (0) {}
	explicit FVector (double v) : X (v), Y (v), Z (v) {}
	FVector (double x, double y, double z) : X (x), Y (y), Z (z) {}
	explicit FVector (const struct FVector2D& v, double z);

	FVector operator+ (const FVector& v) const { return FVector (X + v.X, Y + v.Y, Z + v.Z); }
	FVector operator- (const FVector& v) const { return FVector (X - v.X, Y - v.Y, Z - v.Z); }
	FVector operator* (const FVector& v) const { return FVector (X * v.X, Y * v.Y, Z * v.Z); }
	FVector operator/ (const FVector& v) const { return FVector (X / v.X, Y / v.Y, Z / v.Z); }
	FVector operator- () const { return FVector (-X, -Y, -Z); }
	template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> FVector operator* (S s) const { return FVector (X * s, Y * s, Z * s); }
	template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> FVector operator/ (S s) const { double r = 1.0 / (double)s; return FVector (X * r, Y * r, Z * r); }
	template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> FVector operator+ (S s) const { return FVector (X + s, Y + s, Z + s); }
	template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> FVector operator- (S s) const { return FVector (X - s, Y - s, Z - s); }
	FVector& operator+= (const FVector& v) { X += v.X; Y += v.Y; Z += v.Z; return *this; }
	FVector& operator-= (const FVector& v) { X -= v.X; Y -= v.Y; Z -= v.Z; return *this; }
	FVector& operator*= (const FVector& v) { X *= v.X; Y *= v.Y; Z *= v.Z; return *this; }
	FVector& operator/= (const FVector& v) { X /= v.X; Y /= v.Y; Z /= v.Z; return *this; }
	template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> FVector& operator*= (S s) { X *= s; Y *= s; Z *= s; return *this; }
	template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> FVector& operator/= (S s) { double r = 1.0 / (double)s; X *= r; Y *= r; Z *= r; return *this; }
	bool operator== (const FVector& v) const { return X == v.X && Y == v.Y && Z == v.Z; }
	bool operator!= (const FVector& v) const { return !(*this == v); }
	double operator| (const FVector& v) const { return X * v.X + Y * v.Y + Z * v.Z; }
	FVector operator^ (const FVector& v) const { return FVector (Y * v.Z - Z * v.Y, Z * v.X - X * v.Z, X * v.Y - Y * v.X); }
	double& operator[] (int32 i) { return i == 0 ? X : i == 1 ? Y : Z; }
	double operator[] (int32 i) const { return i == 0 ? X : i == 1 ? Y : Z; }
	double& Component (int32 i) { return (*this)[i]; }
	double Component (int32 i) const { return (*this)[i]; }

	double Size () const { return std::sqrt (X * X + Y * Y + Z * Z); }
	double Length () const { return Size (); }
	double SizeSquared () const { return X * X + Y * Y + Z * Z; }
	double SquaredLength () const { return SizeSquared (); }
	double Size2D () const { return std::sqrt (X * X + Y * Y); }
	double SizeSquared2D () const { return X * X + Y * Y; }
	bool IsNearlyZero (double tol = UE_KINDA_SMALL_NUMBER) const { return std::fabs (X) <= tol && std::fabs (Y) <= tol && std::fabs (Z) <= tol; }
	bool IsZero () const { return X == 0 && Y == 0 && Z == 0; }
	bool IsUnit (double tol = UE_KINDA_SMALL_NUMBER) const { return std::fabs (1.0 - SizeSquared ()) < tol; }
	bool IsNormalized () const { return IsUnit (); }
	bool ContainsNaN () const { return !std::isfinite (X) || !std::isfinite (Y) || !std::isfinite (Z); }
	bool Equals (const FVector& v, double tol = UE_KINDA_SMALL_NUMBER) const { return std::fabs (X - v.X) <= tol && std::fabs (Y - v.Y) <= tol && std::fabs (Z - v.Z) <= tol; }
	bool AllComponentsEqual (double tol = UE_KINDA_SMALL_NUMBER) const { return std::fabs (X - Y) <= tol && std::fabs (X - Z) <= tol && std::fabs (Y - Z) <= tol; }
	FVector GetSafeNormal (double tol = UE_SMALL_NUMBER) const
	{
		const double s = X * X + Y * Y + Z * Z;
		if (s == 1.0) return *this;
		if (s < tol) return ZeroVector;
		const double r = 1.0 / std::sqrt (s);
		return FVector (X * r, Y * r, Z * r);
	}
	FVector GetSafeNormal2D (double tol = UE_SMALL_NUMBER) const
	{
		const double s = X * X + Y * Y;
		if (s == 1.0) return Z == 0 ? *this : FVector (X, Y, 0);
		if (s < tol) return ZeroVector;
		const double r = 1.0 / std::sqrt (s);
		return FVector (X * r, Y * r, 0);
	}
	FVector GetUnsafeNormal () const { const double r = 1.0 / std::sqrt (X * X + Y * Y + Z * Z); return FVector (X * r, Y * r, Z * r); }
	FVector ProjectOnToNormal (const FVector& n) const { const double d = X * n.X + Y * n.Y + Z * n.Z; return FVector (n.X * d, n.Y * d, n.Z * d); }
	bool Normalize (double tol = UE_SMALL_NUMBER)
	{
		const double s = X * X + Y * Y + Z * Z;
		if (s > tol) { const double r = 1.0 / std::sqrt (s); X *= r; Y *= r; Z *= r; return true; }
		return false;
	}
	FVector GetClampedToMaxSize (double maxsize) const
	{
		if (maxsize < UE_KINDA_SMALL_NUMBER) return ZeroVector;
		const double s = SizeSquared ();
		if (s > maxsize * maxsize) { const double r = maxsize / std::sqrt (s); return FVector (X * r, Y * r, Z * r); }
		return *this;
	}
	FVector GetClampedToMaxSize2D (double maxsize) const
	{
		if (maxsize < UE_KINDA_SMALL_NUMBER) return FVector (0, 0, Z);
		const double s = SizeSquared2D ();
		if (s > maxsize * maxsize) { const double r = maxsize / std::sqrt (s); return FVector (X * r, Y * r, Z); }
		return *this;
	}
	FVector GetClampedToSize (double lo, double hi) const
	{
		double s = Size ();
		if (s > UE_SMALL_NUMBER) { const double c = FMath::Clamp (s, lo, hi); return *this * (c / s); }
		return ZeroVector;
	}
	FVector GetAbs () const { return FVector (std::fabs (X), std::fabs (Y), std::fabs (Z)); }
	double GetMax () const { return std::max (std::max (X, Y), Z); }
	double GetMin () const { return std::min (std::min (X, Y), Z); }
	double GetAbsMax () const { return std::max (std::max (std::fabs (X), std::fabs (Y)), std::fabs (Z)); }
	double GetAbsMin () const { return std::min (std::min (std::fabs (X), std::fabs (Y)), std::fabs (Z)); }
	FVector ComponentMax (const FVector& v) const { return FVector (std::max (X, v.X), std::max (Y, v.Y), std::max (Z, v.Z)); }
	FVector ComponentMin (const FVector& v) const { return FVector (std::min (X, v.X), std::min (Y, v.Y), std::min (Z, v.Z)); }
	FVector GetSignVector () const { return FVector (X >= 0 ? 1 : -1, Y >= 0 ? 1 : -1, Z >= 0 ? 1 : -1); }
	double Dot (const FVector& v) const { return *this | v; }
	FVector Cross (const FVector& v) const { return *this ^ v; }
	double HeadingAngle () const { FVector p (X, Y, 0); p = p.GetSafeNormal (); double a = std::acos (FMath::Clamp (p.X, -1.0, 1.0)); return p.Y < 0 ? -a : a; }
	FRotator Rotation () const;
	FRotator ToOrientationRotator () const;
	struct FString ToString () const;

	static double DotProduct (const FVector& a, const FVector& b) { return a | b; }
	static FVector CrossProduct (const FVector& a, const FVector& b) { return a ^ b; }
	static double Dist (const FVector& a, const FVector& b) { return (b - a).Size (); }
	static double Distance (const FVector& a, const FVector& b) { return (b - a).Size (); }
	static double DistSquared (const FVector& a, const FVector& b) { return (b - a).SizeSquared (); }
	static double Dist2D (const FVector& a, const FVector& b) { return (b - a).Size2D (); }
	static double DistXY (const FVector& a, const FVector& b) { return (b - a).Size2D (); }
	static double DistSquared2D (const FVector& a, const FVector& b) { return (b - a).SizeSquared2D (); }
	static double DistSquaredXY (const FVector& a, const FVector& b) { return (b - a).SizeSquared2D (); }
	static FVector Min (const FVector& a, const FVector& b) { return a.ComponentMin (b); }
	static FVector Max (const FVector& a, const FVector& b) { return a.ComponentMax (b); }
	static FVector VectorPlaneProject (const FVector& v, const FVector& n) { return v - n * (v | n); }
	static FVector PointPlaneProject (const FVector& p, const FVector& o, const FVector& n) { return p - n * ((p - o) | n); }
	static bool Parallel (const FVector& a, const FVector& b, double tol = 0.9999) { return std::fabs (a | b) >= tol; }
};
template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> inline FVector operator* (S s, const FVector& v) { return v * s; }
typedef FVector FVector3d;
typedef FVector FVector3f;

struct FVector2D
{
	double X, Y;
	static const FVector2D ZeroVector;
	FVector2D () : X (0), Y (0) {}
	explicit FVector2D (EForceInit) : X (0), Y (0) {}
	explicit FVector2D (double v) : X (v), Y (v) {}
	FVector2D (double x, double y) : X (x), Y (y) {}
	explicit FVector2D (const FVector& v) : X (v.X), Y (v.Y) {}
	FVector2D operator+ (const FVector2D& v) const { return FVector2D (X + v.X, Y + v.Y); }
	FVector2D operator- (const FVector2D& v) const { return FVector2D (X - v.X, Y - v.Y); }
	FVector2D operator* (const FVector2D& v) const { return FVector2D (X * v.X, Y * v.Y); }
	FVector2D operator- () const { return FVector2D (-X, -Y); }
	template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> FVector2D operator* (S s) const { return FVector2D (X * s, Y * s); }
	template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> FVector2D operator/ (S s) const { return FVector2D (X / s, Y / s); }
	FVector2D& operator+= (const FVector2D& v) { X += v.X; Y += v.Y; return *this; }
	FVector2D& operator-= (const FVector2D& v) { X -= v.X; Y -= v.Y; return *this; }
	template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> FVector2D& operator*= (S s) { X *= s; Y *= s; return *this; }
	bool operator== (const FVector2D& v) const { return X == v.X && Y == v.Y; }
	bool operator!= (const FVector2D& v) const { return !(*this == v); }
	double operator| (const FVector2D& v) const { return X * v.X + Y * v.Y; }
	double operator^ (const FVector2D& v) const { return X * v.Y - Y * v.X; }
	double& operator[] (int32 i) { return i ? Y : X; }
	double operator[] (int32 i) const { return i ? Y : X; }
	double Size () const { return std::sqrt (X * X + Y * Y); }
	double Length () const { return Size (); }
	double SizeSquared () const { return X * X + Y * Y; }
	bool IsNearlyZero (double tol = UE_KINDA_SMALL_NUMBER) const { return std::fabs (X) <= tol && std::fabs (Y) <= tol; }
	bool IsZero () const { return X == 0 && Y == 0; }
	bool Equals (const FVector2D& v, double tol = UE_KINDA_SMALL_NUMBER) const { return std::fabs (X - v.X) <= tol && std::fabs (Y - v.Y) <= tol; }
	bool ContainsNaN () const { return !std::isfinite (X) || !std::isfinite (Y); }
	FVector2D GetSafeNormal (double tol = UE_SMALL_NUMBER) const
	{
		const double s = X * X + Y * Y;
		if (s > tol) { const double r = 1.0 / std::sqrt (s); return FVector2D (X * r, Y * r); }
		return FVector2D (0, 0);
	}
	FVector2D GetRotated (double deg) const { double s = std::sin (deg * UE_DOUBLE_PI / 180), c = std::cos (deg * UE_DOUBLE_PI / 180); return FVector2D (c * X - s * Y, s * X + c * Y); }
	static double DotProduct (const FVector2D& a, const FVector2D& b) { return a | b; }
	static double CrossProduct (const FVector2D& a, const FVector2D& b) { return a ^ b; }
	static double Distance (const FVector2D& a, const FVector2D& b) { return (b - a).Size (); }
	static double DistSquared (const FVector2D& a, const FVector2D& b) { return (b - a).SizeSquared (); }
	FVector ToVector (double z = 0) const { return FVector (X, Y, z); }
};
template <typename S, typename = std::enable_if_t<std::is_arithmetic_v<S>>> inline FVector2D operator* (S s, const FVector2D& v) { return v * s; }
inline FVector::FVector (const FVector2D& v, double z) : X (v.X), Y (v.Y), Z (z) {}

struct FRotator
{
	double Pitch, Yaw, Roll;
	static const FRotator ZeroRotator;
	FRotator () : Pitch (0), Yaw (0), Roll (0) {}
	explicit FRotator (EForceInit) : Pitch (0), Yaw (0), Roll (0) {}
	explicit FRotator (double v) : Pitch (v), Yaw (v), Roll (v) {}
	FRotator (double p, double y, double r) : Pitch (p), Yaw (y), Roll (r) {}
	FVector Vector () const
	{
		const double p = Pitch * UE_DOUBLE_PI / 180, y = Yaw * UE_DOUBLE_PI / 180;
		const double cp = std::cos (p), sp = std::sin (p), cy = std::cos (y), sy = std::sin (y);
		return FVector (cp * cy, cp * sy, sp);
	}
	FVector Euler () const { return FVector (Roll, Pitch, Yaw); }
	static double ClampAxis (double a) { a = std::fmod (a, 360.0); if (a < 0) a += 360.0; return a; }
	static double NormalizeAxis (double a) { a = ClampAxis (a); if (a > 180.0) a -= 360.0; return a; }
	FRotator GetNormalized () const { return FRotator (NormalizeAxis (Pitch), NormalizeAxis (Yaw), NormalizeAxis (Roll)); }
	void Normalize () { *this = GetNormalized (); }
	FRotator operator+ (const FRotator& r) const { return FRotator (Pitch + r.Pitch, Yaw + r.Yaw, Roll + r.Roll); }
	FRotator operator- (const FRotator& r) const { return FRotator (Pitch - r.Pitch, Yaw - r.Yaw, Roll - r.Roll); }
	bool operator== (const FRotator& r) const { return Pitch == r.Pitch && Yaw == r.Yaw && Roll == r.Roll; }
	bool Equals (const FRotator& r, double tol = UE_KINDA_SMALL_NUMBER) const
	{
		return std::fabs (NormalizeAxis (Pitch - r.Pitch)) <= tol && std::fabs (NormalizeAxis (Yaw - r.Yaw)) <= tol && std::fabs (NormalizeAxis (Roll - r.Roll)) <= tol;
	}
	bool ContainsNaN () const { return !std::isfinite (Pitch) || !std::isfinite (Yaw) || !std::isfinite (Roll); }
	bool IsNearlyZero (double tol = UE_KINDA_SMALL_NUMBER) const { return std::fabs (NormalizeAxis (Pitch)) <= tol && std::fabs (NormalizeAxis (Yaw)) <= tol && std::fabs (NormalizeAxis (Roll)) <= tol; }
	// the frame built from it, as its rotation matrix's axes
	void GetAxes (FVector& x, FVector& y, FVector& z) const
	{
		const double p = Pitch * UE_DOUBLE_PI / 180, yw = Yaw * UE_DOUBLE_PI / 180, r = Roll * UE_DOUBLE_PI / 180;
		const double sp = std::sin (p), cp = std::cos (p), sy = std::sin (yw), cy = std::cos (yw), sr = std::sin (r), cr = std::cos (r);
		x = FVector (cp * cy, cp * sy, sp);
		y = FVector (sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp);
		z = FVector (-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp);
	}
};
inline FRotator FVector::Rotation () const
{
	return FRotator (std::atan2 (Z, std::sqrt (X * X + Y * Y)) * 180 / UE_DOUBLE_PI, std::atan2 (Y, X) * 180 / UE_DOUBLE_PI, 0);
}
inline FRotator FVector::ToOrientationRotator () const { return Rotation (); }

struct FRotationMatrix
{
	FVector Axes[3];
	explicit FRotationMatrix (const FRotator& r) { r.GetAxes (Axes[0], Axes[1], Axes[2]); }
	FVector GetScaledAxis (int32 axis) const { return Axes[axis]; }
	FVector GetUnitAxis (int32 axis) const { return Axes[axis]; }
	void GetScaledAxes (FVector& x, FVector& y, FVector& z) const { x = Axes[0]; y = Axes[1]; z = Axes[2]; }
	void GetUnitAxes (FVector& x, FVector& y, FVector& z) const { x = Axes[0]; y = Axes[1]; z = Axes[2]; }
	FVector TransformVector (const FVector& v) const { return Axes[0] * v.X + Axes[1] * v.Y + Axes[2] * v.Z; }
};
namespace EAxis { enum Type { None, X, Y, Z }; }

struct FIntVector
{
	int32 X, Y, Z;
	static const FIntVector ZeroValue;
	FIntVector () : X (0), Y (0), Z (0) {}
	explicit FIntVector (int32 v) : X (v), Y (v), Z (v) {}
	FIntVector (int32 x, int32 y, int32 z) : X (x), Y (y), Z (z) {}
	explicit FIntVector (EForceInit) : X (0), Y (0), Z (0) {}
	bool operator== (const FIntVector& v) const { return X == v.X && Y == v.Y && Z == v.Z; }
	bool operator!= (const FIntVector& v) const { return !(*this == v); }
	FIntVector operator+ (const FIntVector& v) const { return FIntVector (X + v.X, Y + v.Y, Z + v.Z); }
	FIntVector operator- (const FIntVector& v) const { return FIntVector (X - v.X, Y - v.Y, Z - v.Z); }
	FIntVector operator* (int32 s) const { return FIntVector (X * s, Y * s, Z * s); }
	int32& operator[] (int32 i) { return i == 0 ? X : i == 1 ? Y : Z; }
	int32 operator[] (int32 i) const { return i == 0 ? X : i == 1 ? Y : Z; }
};
struct FIntPoint
{
	int32 X, Y;
	FIntPoint () : X (0), Y (0) {}
	FIntPoint (int32 x, int32 y) : X (x), Y (y) {}
	bool operator== (const FIntPoint& v) const { return X == v.X && Y == v.Y; }
	bool operator!= (const FIntPoint& v) const { return !(*this == v); }
};

struct FBox
{
	FVector Min, Max;
	uint8 IsValid;

	FBox () : IsValid (0) {}
	explicit FBox (EForceInit) : IsValid (0) {}
	FBox (const FVector& lo, const FVector& hi) : Min (lo), Max (hi), IsValid (1) {}
	FBox (const FVector* points, int32 count) : IsValid (0) { for (int32 i = 0; i < count; i++) *this += points[i]; }

	FBox& operator+= (const FVector& p)
	{
		if (IsValid) { Min = Min.ComponentMin (p); Max = Max.ComponentMax (p); }
		else { Min = Max = p; IsValid = 1; }
		return *this;
	}
	FBox& operator+= (const FBox& b)
	{
		if (IsValid && b.IsValid) { Min = Min.ComponentMin (b.Min); Max = Max.ComponentMax (b.Max); }
		else if (b.IsValid) *this = b;
		return *this;
	}
	FBox operator+ (const FVector& p) const { return FBox (*this) += p; }
	FBox operator+ (const FBox& b) const { return FBox (*this) += b; }
	bool operator== (const FBox& b) const { return Min == b.Min && Max == b.Max && IsValid == b.IsValid; }
	bool operator!= (const FBox& b) const { return !(*this == b); }
	bool Equals (const FBox& b, double tol = UE_KINDA_SMALL_NUMBER) const { return Min.Equals (b.Min, tol) && Max.Equals (b.Max, tol); }
	FVector& operator[] (int32 i) { return i ? Max : Min; }
	const FVector& operator[] (int32 i) const { return i ? Max : Min; }

	FVector GetCenter () const { return (Min + Max) * 0.5; }
	FVector GetExtent () const { return (Max - Min) * 0.5; }
	FVector GetSize () const { return Max - Min; }
	double GetVolume () const { const FVector s = Max - Min; return s.X * s.Y * s.Z; }
	void GetCenterAndExtents (FVector& c, FVector& e) const { e = GetExtent (); c = Min + e; }
	FBox ExpandBy (double w) const { return FBox (Min - FVector (w), Max + FVector (w)); }
	FBox ExpandBy (const FVector& v) const { return FBox (Min - v, Max + v); }
	FBox ExpandBy (const FVector& neg, const FVector& pos) const { return FBox (Min - neg, Max + pos); }
	FBox ShiftBy (const FVector& o) const { return FBox (Min + o, Max + o); }
	FBox MoveTo (const FVector& d) const { const FVector o = d - GetCenter (); return FBox (Min + o, Max + o); }
	bool Intersect (const FBox& b) const
	{
		if (Min.X > b.Max.X || b.Min.X > Max.X) return false;
		if (Min.Y > b.Max.Y || b.Min.Y > Max.Y) return false;
		if (Min.Z > b.Max.Z || b.Min.Z > Max.Z) return false;
		return true;
	}
	bool IntersectXY (const FBox& b) const
	{
		if (Min.X > b.Max.X || b.Min.X > Max.X) return false;
		if (Min.Y > b.Max.Y || b.Min.Y > Max.Y) return false;
		return true;
	}
	FBox Overlap (const FBox& b) const
	{
		if (!Intersect (b)) return FBox (ForceInit);
		return FBox (Min.ComponentMax (b.Min), Max.ComponentMin (b.Max));
	}
	bool IsInside (const FVector& p) const { return p.X > Min.X && p.X < Max.X && p.Y > Min.Y && p.Y < Max.Y && p.Z > Min.Z && p.Z < Max.Z; }
	bool IsInsideOrOn (const FVector& p) const { return p.X >= Min.X && p.X <= Max.X && p.Y >= Min.Y && p.Y <= Max.Y && p.Z >= Min.Z && p.Z <= Max.Z; }
	bool IsInside (const FBox& b) const { return IsInside (b.Min) && IsInside (b.Max); }
	bool IsInsideOrOn (const FBox& b) const { return IsInsideOrOn (b.Min) && IsInsideOrOn (b.Max); }
	bool IsInsideXY (const FVector& p) const { return p.X > Min.X && p.X < Max.X && p.Y > Min.Y && p.Y < Max.Y; }
	bool IsInsideOrOnXY (const FVector& p) const { return p.X >= Min.X && p.X <= Max.X && p.Y >= Min.Y && p.Y <= Max.Y; }
	FVector GetClosestPointTo (const FVector& p) const
	{
		return FVector (FMath::Clamp (p.X, Min.X, Max.X), FMath::Clamp (p.Y, Min.Y, Max.Y), FMath::Clamp (p.Z, Min.Z, Max.Z));
	}
	double ComputeSquaredDistanceToPoint (const FVector& p) const
	{
		double d = 0;
		for (int32 i = 0; i < 3; i++)
		{
			if (p[i] < Min[i]) d += (p[i] - Min[i]) * (p[i] - Min[i]);
			else if (p[i] > Max[i]) d += (p[i] - Max[i]) * (p[i] - Max[i]);
		}
		return d;
	}
	static FBox BuildAABB (const FVector& o, const FVector& e) { return FBox (o - e, o + e); }
	struct FString ToString () const;
};
typedef FBox FBox3d;

/*
==============================================================================

CONTAINERS

==============================================================================
*/

struct FDefaultAllocator {};
template <int N> struct TInlineAllocator {};
template <int N> struct TFixedAllocator {};
struct FDefaultSetAllocator {};

template <typename T> struct TArrayStorage { using Type = T; };
struct FBoolSlot { bool Value; FBoolSlot () : Value (false) {} FBoolSlot (bool b) : Value (b) {} };
template <> struct TArrayStorage<bool> { using Type = FBoolSlot; };

template <typename T> struct TIsPointerT { static constexpr bool Value = std::is_pointer_v<T>; };
// an array of pointers sorts by what they point at
template <typename T, typename P> struct TDereferencePredicate
{
	const P& Pred;
	bool operator() (const T& a, const T& b) const
	{
		if constexpr (std::is_pointer_v<T>) return Pred (*a, *b);
		else return Pred (a, b);
	}
};
struct TLessDefault { template <typename A, typename B> bool operator() (const A& a, const B& b) const { return a < b; } };

template <typename T> class TArrayView;

template <typename T, typename Alloc = FDefaultAllocator>
class TArray
{
	using S = typename TArrayStorage<T>::Type;
	std::vector<S> V;
	static T& R (S& s) { return reinterpret_cast<T&> (s); }
	static const T& R (const S& s) { return reinterpret_cast<const T&> (s); }
public:
	typedef T ElementType;
	typedef int32 SizeType;

	TArray () {}
	TArray (std::initializer_list<T> l) { V.reserve (l.size ()); for (const T& t : l) V.push_back (S (t)); }
	TArray (const T* p, int32 n) { V.reserve (n); for (int32 i = 0; i < n; i++) V.push_back (S (p[i])); }
	template <typename A2> TArray (const TArray<T, A2>& o) { V.reserve (o.Num ()); for (const T& t : o) V.push_back (S (t)); }
	TArray (const TArray& o) = default;
	TArray (TArray&& o) noexcept = default;
	TArray (const TArrayView<const T>& v);
	TArray (const TArrayView<T>& v);
	TArray& operator= (const TArray& o) = default;
	TArray& operator= (TArray&& o) noexcept = default;
	template <typename A2> TArray& operator= (const TArray<T, A2>& o) { V.clear (); for (const T& t : o) V.push_back (S (t)); return *this; }
	TArray& operator= (std::initializer_list<T> l) { V.clear (); for (const T& t : l) V.push_back (S (t)); return *this; }

	int32 Num () const { return (int32)V.size (); }
	int32 Max () const { return (int32)V.capacity (); }
	bool IsEmpty () const { return V.empty (); }
	bool IsValidIndex (int32 i) const { return i >= 0 && i < (int32)V.size (); }
	T* GetData () { return V.empty () ? nullptr : &R (V[0]); }
	const T* GetData () const { return V.empty () ? nullptr : &R (V[0]); }
	static constexpr uint32 GetTypeSize () { return sizeof (T); }
	SIZE_T GetAllocatedSize () const { return V.capacity () * sizeof (T); }
	T& operator[] (int32 i) { return R (V[(size_t)i]); }
	const T& operator[] (int32 i) const { return R (V[(size_t)i]); }
	T& Last (int32 back = 0) { return R (V[V.size () - 1 - back]); }
	const T& Last (int32 back = 0) const { return R (V[V.size () - 1 - back]); }
	T& Top () { return Last (); }
	const T& Top () const { return Last (); }
	T* begin () { return GetData (); }
	T* end () { return GetData () + V.size (); }
	const T* begin () const { return GetData (); }
	const T* end () const { return GetData () + V.size (); }

	int32 Add (const T& t) { V.push_back (S (t)); return (int32)V.size () - 1; }
	int32 Add (T&& t) { V.push_back (S (std::move (t))); return (int32)V.size () - 1; }
	T& Add_GetRef (const T& t) { V.push_back (S (t)); return R (V.back ()); }
	T& Add_GetRef (T&& t) { V.push_back (S (std::move (t))); return R (V.back ()); }
	int32 AddUnique (const T& t) { int32 i = Find (t); return i != INDEX_NONE ? i : Add (t); }
	template <typename... A> int32 Emplace (A&&... a) { V.emplace_back (std::forward<A> (a)...); return (int32)V.size () - 1; }
	template <typename... A> T& Emplace_GetRef (A&&... a) { V.emplace_back (std::forward<A> (a)...); return R (V.back ()); }
	template <typename... A> void EmplaceAt (int32 i, A&&... a) { V.emplace (V.begin () + i, std::forward<A> (a)...); }
	int32 AddDefaulted (int32 n = 1) { int32 i = (int32)V.size (); V.resize (V.size () + n); return i; }
	T& AddDefaulted_GetRef () { V.emplace_back (); return R (V.back ()); }
	int32 AddZeroed (int32 n = 1) { int32 i = (int32)V.size (); V.resize (V.size () + n); if constexpr (std::is_trivially_copyable_v<S>) std::memset ((void*)&V[i], 0, sizeof (S) * n); return i; }
	T& AddZeroed_GetRef () { return (*this)[AddZeroed (1)]; }
	int32 AddUninitialized (int32 n = 1) { return AddDefaulted (n); }
	void Push (const T& t) { Add (t); }
	void Push (T&& t) { Add (std::move (t)); }
	T Pop (bool = true) { T t = std::move (R (V.back ())); V.pop_back (); return t; }
	T Pop (EAllowShrinking) { return Pop (); }
	int32 Insert (const T& t, int32 i) { V.insert (V.begin () + i, S (t)); return i; }
	int32 Insert (T&& t, int32 i) { V.insert (V.begin () + i, S (std::move (t))); return i; }
	int32 Insert (const TArray& o, int32 i) { for (int32 k = 0; k < o.Num (); k++) V.insert (V.begin () + i + k, S (o[k])); return i; }
	int32 Insert (std::initializer_list<T> l, int32 i) { int32 k = 0; for (const T& t : l) V.insert (V.begin () + i + k++, S (t)); return i; }
	void InsertDefaulted (int32 i, int32 n = 1) { V.insert (V.begin () + i, (size_t)n, S ()); }
	T& InsertDefaulted_GetRef (int32 i) { V.insert (V.begin () + i, S ()); return R (V[i]); }
	void InsertUninitialized (int32 i, int32 n = 1) { InsertDefaulted (i, n); }
	void InsertZeroed (int32 i, int32 n = 1) { InsertDefaulted (i, n); }

	template <typename... X> void RemoveAt (int32 i, int32 n = 1, X...) { V.erase (V.begin () + i, V.begin () + i + n); }
	void RemoveAt (int32 i, EAllowShrinking) { V.erase (V.begin () + i); }
	template <typename... X> void RemoveAtSwap (int32 i, int32 n = 1, X...)
	{
		for (int32 k = 0; k < n; k++)
		{
			if (i + k != (int32)V.size () - 1) std::swap (V[i + k], V.back ());
			V.pop_back ();
		}
	}
	void RemoveAtSwap (int32 i, EAllowShrinking) { RemoveAtSwap (i, 1); }
	int32 Remove (const T& t)
	{
		int32 n = 0;
		for (int32 i = (int32)V.size () - 1; i >= 0; i--) if (R (V[i]) == t) { V.erase (V.begin () + i); n++; }
		return n;
	}
	int32 RemoveSingle (const T& t) { int32 i = Find (t); if (i == INDEX_NONE) return 0; RemoveAt (i); return 1; }
	int32 RemoveSwap (const T& t)
	{
		int32 n = 0;
		for (int32 i = 0; i < (int32)V.size (); ) if (R (V[i]) == t) { RemoveAtSwap (i); n++; } else i++;
		return n;
	}
	int32 RemoveSingleSwap (const T& t) { int32 i = Find (t); if (i == INDEX_NONE) return 0; RemoveAtSwap (i); return 1; }
	template <typename P> int32 RemoveAll (const P& p)
	{
		int32 before = (int32)V.size ();
		V.erase (std::remove_if (V.begin (), V.end (), [&] (S& s) { return p (R (s)); }), V.end ());
		return before - (int32)V.size ();
	}
	template <typename P> int32 RemoveAllSwap (const P& p, bool = true)
	{
		int32 n = 0;
		for (int32 i = 0; i < (int32)V.size (); ) if (p (R (V[i]))) { RemoveAtSwap (i); n++; } else i++;
		return n;
	}
	void Reset (int32 slack = 0) { V.clear (); if (slack) V.reserve (slack); }
	void Empty (int32 slack = 0) { V.clear (); V.shrink_to_fit (); if (slack) V.reserve (slack); }
	void Reserve (int32 n) { if (n > 0) V.reserve (n); }
	void Shrink () { V.shrink_to_fit (); }
	template <typename... X> void SetNum (int32 n, X...) { V.resize (n); }
	void SetNumZeroed (int32 n, bool = true) { int32 old = (int32)V.size (); V.resize (n); if (n > old && std::is_trivially_copyable_v<S>) std::memset ((void*)&V[old], 0, sizeof (S) * (n - old)); }
	template <typename... X> void SetNumUninitialized (int32 n, X...) { V.resize (n); }
	void Init (const T& t, int32 n) { V.assign ((size_t)n, S (t)); }
	void Append (const TArray& o) { for (const T& t : o) V.push_back (S (t)); }
	template <typename A2> void Append (const TArray<T, A2>& o) { for (const T& t : o) V.push_back (S (t)); }
	void Append (TArray&& o) { for (T& t : o) V.push_back (S (std::move (t))); o.V.clear (); }
	void Append (const T* p, int32 n) { for (int32 i = 0; i < n; i++) V.push_back (S (p[i])); }
	void Append (std::initializer_list<T> l) { for (const T& t : l) V.push_back (S (t)); }
	void Append (const TArrayView<const T>& v);
	TArray& operator+= (const TArray& o) { Append (o); return *this; }
	TArray& operator+= (std::initializer_list<T> l) { Append (l); return *this; }
	void Swap (int32 a, int32 b) { std::swap (V[a], V[b]); }
	void SwapMemory (int32 a, int32 b) { std::swap (V[a], V[b]); }

	template <typename K> int32 Find (const K& k) const { for (int32 i = 0; i < (int32)V.size (); i++) if (R (V[i]) == k) return i; return INDEX_NONE; }
	bool Find (const T& t, int32& out) const { out = Find (t); return out != INDEX_NONE; }
	int32 FindLast (const T& t) const { for (int32 i = (int32)V.size () - 1; i >= 0; i--) if (R (V[i]) == t) return i; return INDEX_NONE; }
	bool FindLast (const T& t, int32& out) const { out = FindLast (t); return out != INDEX_NONE; }
	template <typename P> int32 FindLastByPredicate (const P& p) const { for (int32 i = (int32)V.size () - 1; i >= 0; i--) if (p (R (V[i]))) return i; return INDEX_NONE; }
	template <typename K> bool Contains (const K& k) const { return Find (k) != INDEX_NONE; }
	template <typename P> bool ContainsByPredicate (const P& p) const { for (const S& s : V) if (p (R (s))) return true; return false; }
	template <typename P> T* FindByPredicate (const P& p) { for (S& s : V) if (p (R (s))) return &R (s); return nullptr; }
	template <typename P> const T* FindByPredicate (const P& p) const { for (const S& s : V) if (p (R (s))) return &R (s); return nullptr; }
	template <typename K> T* FindByKey (const K& k) { for (S& s : V) if (R (s) == k) return &R (s); return nullptr; }
	template <typename K> const T* FindByKey (const K& k) const { for (const S& s : V) if (R (s) == k) return &R (s); return nullptr; }
	template <typename K> int32 IndexOfByKey (const K& k) const { for (int32 i = 0; i < (int32)V.size (); i++) if (R (V[i]) == k) return i; return INDEX_NONE; }
	template <typename P> int32 IndexOfByPredicate (const P& p) const { for (int32 i = 0; i < (int32)V.size (); i++) if (p (R (V[i]))) return i; return INDEX_NONE; }
	template <typename P> TArray FilterByPredicate (const P& p) const { TArray o; for (const S& s : V) if (p (R (s))) o.Add (R (s)); return o; }

	void Sort () { std::sort (begin (), end (), TDereferencePredicate<T, TLessDefault>{TLessDefault ()}); }
	template <typename P> void Sort (const P& p) { std::sort (begin (), end (), TDereferencePredicate<T, P>{p}); }
	void StableSort () { std::stable_sort (begin (), end (), TDereferencePredicate<T, TLessDefault>{TLessDefault ()}); }
	template <typename P> void StableSort (const P& p) { std::stable_sort (begin (), end (), TDereferencePredicate<T, P>{p}); }

	// a heap: its top is the least by the predicate
	template <typename P> void Heapify (const P& p) { std::make_heap (begin (), end (), [&] (const T& a, const T& b) { return p (b, a); }); }
	void Heapify () { Heapify (TLessDefault ()); }
	template <typename P> int32 HeapPush (const T& t, const P& p) { Add (t); std::push_heap (begin (), end (), [&] (const T& a, const T& b) { return p (b, a); }); return Num () - 1; }
	template <typename P> int32 HeapPush (T&& t, const P& p) { Add (std::move (t)); std::push_heap (begin (), end (), [&] (const T& a, const T& b) { return p (b, a); }); return Num () - 1; }
	int32 HeapPush (const T& t) { return HeapPush (t, TLessDefault ()); }
	template <typename P> void HeapPop (T& out, const P& p, bool = true) { std::pop_heap (begin (), end (), [&] (const T& a, const T& b) { return p (b, a); }); out = std::move (Last ()); V.pop_back (); }
	template <typename P> void HeapPop (T& out, const P& p, EAllowShrinking) { HeapPop (out, p); }
	void HeapPop (T& out, bool = true) { HeapPop (out, TLessDefault ()); }
	template <typename P> void HeapPopDiscard (const P& p, bool = true) { T t; HeapPop (t, p); }
	T& HeapTop () { return (*this)[0]; }
	const T& HeapTop () const { return (*this)[0]; }

	bool operator== (const TArray& o) const
	{
		if (Num () != o.Num ()) return false;
		for (int32 i = 0; i < Num (); i++) if (!((*this)[i] == o[i])) return false;
		return true;
	}
	bool operator!= (const TArray& o) const { return !(*this == o); }
};

template <typename T>
class TArrayView
{
	T* Data;
	int32 Count;
public:
	using ElementType = T;
	TArrayView () : Data (nullptr), Count (0) {}
	TArrayView (T* p, int32 n) : Data (p), Count (n) {}
	template <typename U, typename A, typename = std::enable_if_t<std::is_same_v<std::remove_const_t<T>, U>>> TArrayView (TArray<U, A>& a) : Data (a.GetData ()), Count (a.Num ()) {}
	template <typename U, typename A, typename = std::enable_if_t<std::is_same_v<std::remove_const_t<T>, U> && std::is_const_v<T>>> TArrayView (const TArray<U, A>& a) : Data (a.GetData ()), Count (a.Num ()) {}
	template <typename U, typename = std::enable_if_t<std::is_same_v<std::remove_const_t<T>, U> && std::is_const_v<T>>> TArrayView (const TArrayView<U>& v) : Data (v.GetData ()), Count (v.Num ()) {}
	template <int N> TArrayView (T (&a)[N]) : Data (a), Count (N) {}
	TArrayView (std::initializer_list<std::remove_const_t<T>> l) : Data (l.begin ()), Count ((int32)l.size ()) {}
	int32 Num () const { return Count; }
	bool IsEmpty () const { return Count == 0; }
	bool IsValidIndex (int32 i) const { return i >= 0 && i < Count; }
	T* GetData () const { return Data; }
	T& operator[] (int32 i) const { return Data[i]; }
	T& Last (int32 back = 0) const { return Data[Count - 1 - back]; }
	T* begin () const { return Data; }
	T* end () const { return Data + Count; }
	TArrayView Slice (int32 i, int32 n) const { return TArrayView (Data + i, n); }
	TArrayView Left (int32 n) const { return TArrayView (Data, std::min (n, Count)); }
	TArrayView RightChop (int32 n) const { return n >= Count ? TArrayView () : TArrayView (Data + n, Count - n); }
	template <typename K> int32 Find (const K& k) const { for (int32 i = 0; i < Count; i++) if (Data[i] == k) return i; return INDEX_NONE; }
	template <typename K> bool Contains (const K& k) const { return Find (k) != INDEX_NONE; }
	template <typename K> int32 IndexOfByKey (const K& k) const { return Find (k); }
	template <typename P> int32 IndexOfByPredicate (const P& p) const { for (int32 i = 0; i < Count; i++) if (p (Data[i])) return i; return INDEX_NONE; }
	template <typename P> bool ContainsByPredicate (const P& p) const { return IndexOfByPredicate (p) != INDEX_NONE; }
	template <typename P> T* FindByPredicate (const P& p) const { for (int32 i = 0; i < Count; i++) if (p (Data[i])) return Data + i; return nullptr; }
};
template <typename T> using TConstArrayView = TArrayView<const T>;
template <typename T, typename A> inline TArray<T, A>::TArray (const TArrayView<const T>& v) { for (const T& t : v) V.push_back (S (t)); }
template <typename T, typename A> inline TArray<T, A>::TArray (const TArrayView<T>& v) { for (const T& t : v) V.push_back (S (t)); }
template <typename T, typename A> inline void TArray<T, A>::Append (const TArrayView<const T>& v) { for (const T& t : v) V.push_back (S (t)); }
template <typename T, typename A> inline TArrayView<T> MakeArrayView (TArray<T, A>& a) { return TArrayView<T> (a.GetData (), a.Num ()); }
template <typename T, typename A> inline TArrayView<const T> MakeArrayView (const TArray<T, A>& a) { return TArrayView<const T> (a.GetData (), a.Num ()); }
template <typename T> inline TArrayView<T> MakeArrayView (T* p, int32 n) { return TArrayView<T> (p, n); }
template <typename T, int N> inline TArrayView<T> MakeArrayView (T (&a)[N]) { return TArrayView<T> (a, N); }
template <typename T> inline TArrayView<const T> MakeConstArrayView (const T* p, int32 n) { return TArrayView<const T> (p, n); }

template <typename Allocator = void> class TBitArray
{
	std::vector<bool> B;
	template <typename> friend class TConstSetBitIterator;
public:
	TBitArray () {}
	TBitArray (bool v, int32 n) : B ((size_t)n, v) {}
	void Init (bool v, int32 n) { B.assign ((size_t)n, v); }
	int32 Num () const { return (int32)B.size (); }
	int32 Add (bool v) { B.push_back (v); return (int32)B.size () - 1; }
	void SetNum (int32 n, bool v) { B.resize (n, v); }
	void Empty () { B.clear (); }
	void Reset () { B.clear (); }
	bool IsValidIndex (int32 i) const { return i >= 0 && i < (int32)B.size (); }
	std::vector<bool>::reference operator[] (int32 i) { return B[i]; }
	bool operator[] (int32 i) const { return B[i]; }
	int32 Find (bool v) const { for (int32 i = 0; i < (int32)B.size (); i++) if (B[i] == v) return i; return INDEX_NONE; }
	bool Contains (bool v) const { return Find (v) != INDEX_NONE; }
	int32 CountSetBits () const { int32 n = 0; for (bool b : B) n += b; return n; }
};

// each set bit's index, in order
template <typename Allocator = void> class TConstSetBitIterator
{
	const std::vector<bool>& B;
	int32 I;
	void Skip () { while (I < (int32)B.size () && !B[I]) I++; }
public:
	explicit TConstSetBitIterator (const TBitArray<Allocator>& a, int32 start = 0) : B (a.B), I (start) { Skip (); }
	explicit operator bool () const { return I < (int32)B.size (); }
	TConstSetBitIterator& operator++ () { I++; Skip (); return *this; }
	int32 GetIndex () const { return I; }
};

template <typename K, typename V> struct TPair
{
	K Key;
	V Value;
	TPair () : Key (), Value () {}
	TPair (const K& k, const V& v) : Key (k), Value (v) {}
	template <typename K2, typename V2> TPair (K2&& k, V2&& v) : Key (std::forward<K2> (k)), Value (std::forward<V2> (v)) {}
	bool operator== (const TPair& o) const { return Key == o.Key && Value == o.Value; }
	bool operator!= (const TPair& o) const { return !(*this == o); }
	bool operator< (const TPair& o) const { return Key < o.Key || (!(o.Key < Key) && Value < o.Value); }
};
template <typename K, typename V> inline TPair<std::decay_t<K>, std::decay_t<V>> MakeTuple (K&& k, V&& v) { return TPair<std::decay_t<K>, std::decay_t<V>> (std::forward<K> (k), std::forward<V> (v)); }

/*
==============================================================================

STRINGS

==============================================================================
*/

struct FCString
{
	static int32 Strlen (const TCHAR* s) { return s ? (int32)std::strlen (s) : 0; }
	static int32 Strcmp (const TCHAR* a, const TCHAR* b) { return std::strcmp (a, b); }
	static int32 Stricmp (const TCHAR* a, const TCHAR* b)
	{
		for (;; a++, b++)
		{
			int ca = std::tolower ((unsigned char)*a), cb = std::tolower ((unsigned char)*b);
			if (ca != cb) return ca - cb;
			if (!ca) return 0;
		}
	}
	static int32 Strnicmp (const TCHAR* a, const TCHAR* b, SIZE_T n)
	{
		for (SIZE_T i = 0; i < n; i++, a++, b++)
		{
			int ca = std::tolower ((unsigned char)*a), cb = std::tolower ((unsigned char)*b);
			if (ca != cb) return ca - cb;
			if (!ca) return 0;
		}
		return 0;
	}
	static int32 Strncmp (const TCHAR* a, const TCHAR* b, SIZE_T n) { return std::strncmp (a, b, n); }
	static int32 Atoi (const TCHAR* s) { return (int32)std::atoi (s); }
	static int64 Atoi64 (const TCHAR* s) { return std::atoll (s); }
	static float Atof (const TCHAR* s) { return (float)std::atof (s); }
	static double Atod (const TCHAR* s) { return std::atof (s); }
	static int32 Strtoi (const TCHAR* s, TCHAR** end, int32 base) { return (int32)std::strtol (s, end, base); }
	static uint64 Strtoui64 (const TCHAR* s, TCHAR** end, int32 base) { return std::strtoull (s, end, base); }
	static const TCHAR* Strstr (const TCHAR* a, const TCHAR* b) { return std::strstr (a, b); }
	static const TCHAR* Stristr (const TCHAR* a, const TCHAR* b)
	{
		if (!*b) return a;
		for (; *a; a++) if (!Strnicmp (a, b, std::strlen (b))) return a;
		return nullptr;
	}
	static bool IsNumeric (const TCHAR* s)
	{
		if (*s == '-' || *s == '+') s++;
		bool dot = false, digits = false;
		for (; *s; s++)
		{
			if (*s == '.') { if (dot) return false; dot = true; }
			else if (std::isdigit ((unsigned char)*s)) digits = true;
			else return false;
		}
		return digits;
	}
};
struct FChar
{
	static bool IsAlnum (TCHAR c) { return std::isalnum ((unsigned char)c) != 0; }
	static bool IsAlpha (TCHAR c) { return std::isalpha ((unsigned char)c) != 0; }
	static bool IsDigit (TCHAR c) { return std::isdigit ((unsigned char)c) != 0; }
	static bool IsWhitespace (TCHAR c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
	static bool IsUpper (TCHAR c) { return std::isupper ((unsigned char)c) != 0; }
	static bool IsLower (TCHAR c) { return std::islower ((unsigned char)c) != 0; }
	static bool IsPunct (TCHAR c) { return std::ispunct ((unsigned char)c) != 0; }
	static TCHAR ToLower (TCHAR c) { return (TCHAR)std::tolower ((unsigned char)c); }
	static TCHAR ToUpper (TCHAR c) { return (TCHAR)std::toupper ((unsigned char)c); }
};

struct FString
{
	std::string S;

	FString () {}
	FString (const TCHAR* s) : S (s ? s : "") {}
	FString (const std::string& s) : S (s) {}
	FString (std::string&& s) : S (std::move (s)) {}
	FString (int32 n, const TCHAR* s) : S (s, (size_t)n) {}
	explicit FString (const TArray<TCHAR>& a) : S (a.GetData () ? std::string (a.GetData ()) : std::string ()) {}

	const TCHAR* operator* () const { return S.c_str (); }
	TCHAR& operator[] (int32 i) { return S[(size_t)i]; }
	TCHAR operator[] (int32 i) const { return S[(size_t)i]; }
	int32 Len () const { return (int32)S.size (); }
	bool IsEmpty () const { return S.empty (); }
	bool IsValidIndex (int32 i) const { return i >= 0 && i < Len (); }
	void Empty (int32 slack = 0) { S.clear (); if (slack) S.reserve (slack); }
	void Reset (int32 slack = 0) { S.clear (); if (slack) S.reserve (slack); }
	void Reserve (int32 n) { S.reserve (n); }
	void Shrink () { S.shrink_to_fit (); }
	const TCHAR* GetCharArrayData () const { return S.c_str (); }
	TArray<TCHAR> GetCharArray () const { TArray<TCHAR> a (S.c_str (), Len () + 1); return a; }
	auto begin () { return S.begin (); }
	auto end () { return S.end (); }
	auto begin () const { return S.begin (); }
	auto end () const { return S.end (); }

	static int32 CompareChars (const std::string& a, const std::string& b, ESearchCase::Type c)
	{
		return c == ESearchCase::CaseSensitive ? std::strcmp (a.c_str (), b.c_str ()) : FCString::Stricmp (a.c_str (), b.c_str ());
	}
	bool Equals (const FString& o, ESearchCase::Type c = ESearchCase::CaseSensitive) const
	{
		return c == ESearchCase::CaseSensitive ? S == o.S : (S.size () == o.S.size () && !FCString::Stricmp (S.c_str (), o.S.c_str ()));
	}
	int32 Compare (const FString& o, ESearchCase::Type c = ESearchCase::CaseSensitive) const { return CompareChars (S, o.S, c); }
	// the comparison operators ignore case
	friend bool operator== (const FString& a, const FString& b) { return a.Equals (b, ESearchCase::IgnoreCase); }
	friend bool operator== (const FString& a, const TCHAR* b) { return !FCString::Stricmp (a.S.c_str (), b ? b : ""); }
	friend bool operator== (const TCHAR* a, const FString& b) { return b == a; }
	friend bool operator!= (const FString& a, const FString& b) { return !(a == b); }
	friend bool operator!= (const FString& a, const TCHAR* b) { return !(a == b); }
	friend bool operator!= (const TCHAR* a, const FString& b) { return !(b == a); }
	friend bool operator< (const FString& a, const FString& b) { return FCString::Stricmp (a.S.c_str (), b.S.c_str ()) < 0; }
	friend bool operator> (const FString& a, const FString& b) { return FCString::Stricmp (a.S.c_str (), b.S.c_str ()) > 0; }
	friend bool operator<= (const FString& a, const FString& b) { return FCString::Stricmp (a.S.c_str (), b.S.c_str ()) <= 0; }
	friend bool operator>= (const FString& a, const FString& b) { return FCString::Stricmp (a.S.c_str (), b.S.c_str ()) >= 0; }

	FString& operator+= (const FString& o) { S += o.S; return *this; }
	FString& operator+= (const TCHAR* o) { S += o; return *this; }
	FString& operator+= (TCHAR c) { S += c; return *this; }
	friend FString operator+ (const FString& a, const FString& b) { return FString (a.S + b.S); }
	friend FString operator+ (const FString& a, const TCHAR* b) { return FString (a.S + b); }
	friend FString operator+ (const TCHAR* a, const FString& b) { return FString (std::string (a) + b.S); }
	friend FString operator+ (FString&& a, const FString& b) { a.S += b.S; return std::move (a); }
	friend FString operator+ (FString&& a, const TCHAR* b) { a.S += b; return std::move (a); }
	// a path joined: one slash between
	friend FString operator/ (const FString& a, const FString& b)
	{
		FString r (a);
		if (!r.S.empty () && r.S.back () != '/' && r.S.back () != '\\' && !b.S.empty () && b.S[0] != '/') r.S += '/';
		r.S += b.S;
		return r;
	}
	friend FString operator/ (const FString& a, const TCHAR* b) { return a / FString (b); }
	friend FString operator/ (const TCHAR* a, const FString& b) { return FString (a) / b; }
	FString& operator/= (const FString& b) { *this = *this / b; return *this; }
	FString& operator/= (const TCHAR* b) { *this = *this / FString (b); return *this; }

	void AppendChar (TCHAR c) { S += c; }
	FString& Append (const FString& o) { S += o.S; return *this; }
	FString& Append (const TCHAR* o) { S += o; return *this; }
	FString& Append (const TCHAR* o, int32 n) { S.append (o, (size_t)n); return *this; }
	void AppendInt (int32 n) { S += std::to_string (n); }
	void InsertAt (int32 i, TCHAR c) { S.insert ((size_t)i, 1, c); }
	void InsertAt (int32 i, const FString& o) { S.insert ((size_t)i, o.S); }
	void RemoveAt (int32 i, int32 n = 1, bool = true) { S.erase ((size_t)i, (size_t)n); }

	static FString Printf (const TCHAR* fmt, ...) __attribute__ ((format (printf, 1, 2)))
	{
		va_list a, b;
		va_start (a, fmt);
		va_copy (b, a);
		int n = std::vsnprintf (nullptr, 0, fmt, a);
		va_end (a);
		std::string s (n > 0 ? (size_t)n : 0, '\0');
		if (n > 0) std::vsnprintf (&s[0], (size_t)n + 1, fmt, b);
		va_end (b);
		return FString (std::move (s));
	}
	static FString FromInt (int32 n) { return FString (std::to_string (n)); }
	static FString SanitizeFloat (double v, int32 minfrac = 1)
	{
		char b[64];
		std::snprintf (b, sizeof (b), "%f", v);
		std::string s (b);
		size_t dot = s.find ('.');
		if (dot != std::string::npos)
		{
			while (s.size () > dot + 1 + (size_t)minfrac && s.back () == '0') s.pop_back ();
			if (minfrac == 0 && s.back () == '.') s.pop_back ();
		}
		return FString (s);
	}
	static FString Chr (TCHAR c) { return FString (std::string (1, c)); }
	static FString ChrN (int32 n, TCHAR c) { return FString (std::string ((size_t)std::max (n, 0), c)); }
	template <typename C> static FString Join (const C& items, const TCHAR* sep)
	{
		FString r;
		bool first = true;
		for (const auto& i : items) { if (!first) r += sep; r += FString (i); first = false; }
		return r;
	}

	FString ToLower () const { std::string s (S); for (char& c : s) c = (char)std::tolower ((unsigned char)c); return FString (s); }
	FString ToUpper () const { std::string s (S); for (char& c : s) c = (char)std::toupper ((unsigned char)c); return FString (s); }
	void ToLowerInline () { for (char& c : S) c = (char)std::tolower ((unsigned char)c); }
	void ToUpperInline () { for (char& c : S) c = (char)std::toupper ((unsigned char)c); }
	FString Left (int32 n) const { return FString (S.substr (0, (size_t)FMath::Clamp (n, 0, Len ()))); }
	FString Right (int32 n) const { n = FMath::Clamp (n, 0, Len ()); return FString (S.substr (S.size () - n)); }
	FString Mid (int32 i, int32 n = MAX_int32) const
	{
		if (i < 0) { n += i; i = 0; }
		if (i >= Len () || n <= 0) return FString ();
		return FString (S.substr ((size_t)i, (size_t)std::min<int64> (n, Len () - i)));
	}
	FString LeftChop (int32 n) const { return Left (Len () - n); }
	FString RightChop (int32 n) const { return Mid (n); }
	void LeftInline (int32 n, bool = true) { *this = Left (n); }
	void LeftChopInline (int32 n, bool = true) { *this = LeftChop (n); }
	void RightInline (int32 n, bool = true) { *this = Right (n); }
	void RightChopInline (int32 n, bool = true) { *this = RightChop (n); }
	void MidInline (int32 i, int32 n = MAX_int32, bool = true) { *this = Mid (i, n); }

	bool StartsWith (const FString& p, ESearchCase::Type c = ESearchCase::IgnoreCase) const
	{
		if (p.Len () > Len ()) return false;
		return c == ESearchCase::CaseSensitive ? !std::strncmp (S.c_str (), p.S.c_str (), p.S.size ()) : !FCString::Strnicmp (S.c_str (), p.S.c_str (), p.S.size ());
	}
	bool EndsWith (const FString& p, ESearchCase::Type c = ESearchCase::IgnoreCase) const
	{
		if (p.Len () > Len ()) return false;
		const char* t = S.c_str () + S.size () - p.S.size ();
		return c == ESearchCase::CaseSensitive ? !std::strcmp (t, p.S.c_str ()) : !FCString::Stricmp (t, p.S.c_str ());
	}
	int32 Find (const FString& p, ESearchCase::Type c = ESearchCase::IgnoreCase, ESearchDir::Type d = ESearchDir::FromStart, int32 from = INDEX_NONE) const
	{
		std::string h = S, n = p.S;
		if (c == ESearchCase::IgnoreCase) { for (char& ch : h) ch = (char)std::tolower ((unsigned char)ch); for (char& ch : n) ch = (char)std::tolower ((unsigned char)ch); }
		size_t r;
		if (d == ESearchDir::FromStart) r = h.find (n, from == INDEX_NONE ? 0 : (size_t)from);
		else r = h.rfind (n, from == INDEX_NONE ? std::string::npos : (size_t)std::max (from - 1, 0));
		return r == std::string::npos ? INDEX_NONE : (int32)r;
	}
	bool Contains (const FString& p, ESearchCase::Type c = ESearchCase::IgnoreCase, ESearchDir::Type d = ESearchDir::FromStart) const { return Find (p, c, d) != INDEX_NONE; }
	bool FindChar (TCHAR ch, int32& i) const { size_t r = S.find (ch); i = r == std::string::npos ? INDEX_NONE : (int32)r; return i != INDEX_NONE; }
	bool FindLastChar (TCHAR ch, int32& i) const { size_t r = S.rfind (ch); i = r == std::string::npos ? INDEX_NONE : (int32)r; return i != INDEX_NONE; }
	bool Split (const FString& sep, FString* l, FString* r, ESearchCase::Type c = ESearchCase::IgnoreCase, ESearchDir::Type d = ESearchDir::FromStart) const
	{
		int32 i = Find (sep, c, d);
		if (i == INDEX_NONE) return false;
		if (l) *l = Left (i);
		if (r) *r = Mid (i + sep.Len ());
		return true;
	}
	int32 ParseIntoArray (TArray<FString>& out, const TCHAR* sep, bool cullempty = true) const
	{
		out.Reset ();
		const size_t sl = std::strlen (sep);
		size_t start = 0;
		while (true)
		{
			size_t at = sl ? S.find (sep, start) : std::string::npos;
			std::string part = S.substr (start, at == std::string::npos ? std::string::npos : at - start);
			if (!cullempty || !part.empty ()) out.Add (FString (part));
			if (at == std::string::npos) break;
			start = at + sl;
		}
		return out.Num ();
	}
	int32 ParseIntoArrayLines (TArray<FString>& out, bool cullempty = true) const
	{
		out.Reset ();
		std::string cur;
		for (char c : S)
		{
			if (c == '\n' || c == '\r') { if (!cullempty || !cur.empty ()) out.Add (FString (cur)); cur.clear (); }
			else cur += c;
		}
		if (!cullempty || !cur.empty ()) out.Add (FString (cur));
		if (cullempty) out.RemoveAll ([] (const FString& s) { return s.IsEmpty (); });
		return out.Num ();
	}
	int32 ParseIntoArrayWS (TArray<FString>& out) const
	{
		out.Reset ();
		std::string cur;
		for (char c : S)
		{
			if (FChar::IsWhitespace (c)) { if (!cur.empty ()) out.Add (FString (cur)); cur.clear (); }
			else cur += c;
		}
		if (!cur.empty ()) out.Add (FString (cur));
		return out.Num ();
	}
	FString Replace (const TCHAR* from, const TCHAR* to, ESearchCase::Type c = ESearchCase::IgnoreCase) const
	{
		FString r (*this);
		r.ReplaceInline (from, to, c);
		return r;
	}
	int32 ReplaceInline (const TCHAR* from, const TCHAR* to, ESearchCase::Type c = ESearchCase::IgnoreCase)
	{
		const FString f (from), t (to);
		if (f.IsEmpty ()) return 0;
		int32 n = 0, at = 0;
		std::string out;
		while (true)
		{
			int32 i = Find (f, c, ESearchDir::FromStart, at);
			if (i == INDEX_NONE) { out += S.substr ((size_t)at); break; }
			out += S.substr ((size_t)at, (size_t)(i - at));
			out += t.S;
			at = i + f.Len ();
			n++;
		}
		S = out;
		return n;
	}
	FString ReplaceCharWithEscapedChar () const { return *this; }
	FString TrimStart () const { size_t i = 0; while (i < S.size () && FChar::IsWhitespace (S[i])) i++; return FString (S.substr (i)); }
	FString TrimEnd () const { size_t n = S.size (); while (n > 0 && FChar::IsWhitespace (S[n - 1])) n--; return FString (S.substr (0, n)); }
	FString TrimStartAndEnd () const { return TrimStart ().TrimEnd (); }
	void TrimStartInline () { *this = TrimStart (); }
	void TrimEndInline () { *this = TrimEnd (); }
	void TrimStartAndEndInline () { *this = TrimStartAndEnd (); }
	FString TrimQuotes (bool* quoted = nullptr) const
	{
		if (S.size () >= 2 && S.front () == '"' && S.back () == '"') { if (quoted) *quoted = true; return FString (S.substr (1, S.size () - 2)); }
		if (quoted) *quoted = false;
		return *this;
	}
	bool IsNumeric () const { return !S.empty () && FCString::IsNumeric (S.c_str ()); }
	FString Reverse () const { std::string s (S); std::reverse (s.begin (), s.end ()); return FString (s); }
	FString LeftPad (int32 n) const { return Len () >= n ? *this : ChrN (n - Len (), ' ') + *this; }
	FString RightPad (int32 n) const { return Len () >= n ? *this : *this + ChrN (n - Len (), ' '); }
};
inline FString LexToString (const FString& s) { return s; }
inline FString LexToString (int32 v) { return FString::FromInt (v); }
inline FString LexToString (uint32 v) { return FString (std::to_string (v)); }
inline FString LexToString (int64 v) { return FString (std::to_string (v)); }
inline FString LexToString (uint64 v) { return FString (std::to_string (v)); }
inline FString LexToString (float v) { return FString::SanitizeFloat (v); }
inline FString LexToString (double v) { return FString::SanitizeFloat (v); }
inline FString LexToString (bool v) { return FString (v ? "true" : "false"); }
inline void LexFromString (int32& o, const TCHAR* s) { o = FCString::Atoi (s); }
inline void LexFromString (float& o, const TCHAR* s) { o = FCString::Atof (s); }
inline void LexFromString (double& o, const TCHAR* s) { o = FCString::Atod (s); }
inline FString FVector::ToString () const { return FString::Printf ("X=%3.3f Y=%3.3f Z=%3.3f", X, Y, Z); }
inline FString FBox::ToString () const { return FString::Printf ("IsValid=%s, Min=(%s), Max=(%s)", IsValid ? "true" : "false", *Min.ToString (), *Max.ToString ()); }

struct FTCHARToUTF8
{
	const TCHAR* P;
	explicit FTCHARToUTF8 (const TCHAR* s) : P (s) {}
	FTCHARToUTF8 (const TCHAR* s, int32) : P (s) {}
	const ANSICHAR* Get () const { return P; }
	int32 Length () const { return (int32)std::strlen (P); }
};
struct FUTF8ToTCHAR
{
	std::string S;
	explicit FUTF8ToTCHAR (const ANSICHAR* s) : S (s) {}
	FUTF8ToTCHAR (const ANSICHAR* s, int32 n) : S (s, (size_t)n) {}
	const TCHAR* Get () const { return S.c_str (); }
	int32 Length () const { return (int32)S.size (); }
};
#define TCHAR_TO_UTF8(s)	(s)
#define UTF8_TO_TCHAR(s)	(s)
#define TCHAR_TO_ANSI(s)	(s)
#define ANSI_TO_TCHAR(s)	(s)

/*
==============================================================================

HASHES, MAPS AND SETS

==============================================================================
*/

inline uint32 HashCombine (uint32 a, uint32 c)
{
	uint32 b = 0x9e3779b9;
	a += b;
	a -= b; a -= c; a ^= (c >> 13);
	b -= c; b -= a; b ^= (a << 8);
	c -= a; c -= b; c ^= (b >> 13);
	a -= b; a -= c; a ^= (c >> 12);
	b -= c; b -= a; b ^= (a << 16);
	c -= a; c -= b; c ^= (b >> 5);
	a -= b; a -= c; a ^= (c >> 3);
	b -= c; b -= a; b ^= (a << 10);
	c -= a; c -= b; c ^= (b >> 15);
	return c;
}
inline uint32 HashCombineFast (uint32 a, uint32 b) { return a ^ (b + 0x9e3779b9 + (a << 6) + (a >> 2)); }
inline uint32 GetTypeHash (int32 v) { return (uint32)v; }
inline uint32 GetTypeHash (uint32 v) { return v; }
inline uint32 GetTypeHash (int64 v) { return (uint32)v + ((uint32)(v >> 32) * 23); }
inline uint32 GetTypeHash (uint64 v) { return (uint32)v + ((uint32)(v >> 32) * 23); }
inline uint32 GetTypeHash (int16 v) { return (uint32)v; }
inline uint32 GetTypeHash (uint16 v) { return (uint32)v; }
inline uint32 GetTypeHash (int8 v) { return (uint32)v; }
inline uint32 GetTypeHash (uint8 v) { return (uint32)v; }
inline uint32 GetTypeHash (bool v) { return (uint32)v; }
inline uint32 GetTypeHash (float v) { uint32 u; std::memcpy (&u, &v, 4); return u; }
inline uint32 GetTypeHash (double v) { uint64 u; std::memcpy (&u, &v, 8); return GetTypeHash (u); }
template <typename T> inline uint32 GetTypeHash (T* p) { return GetTypeHash ((uint64)(uintptr_t)p); }
inline uint32 GetTypeHash (const FString& s)
{
	uint32 h = 2166136261u;
	for (char c : s.S) { h ^= (uint8)std::tolower ((unsigned char)c); h *= 16777619u; }
	return h;
}
inline uint32 GetTypeHash (const FIntVector& v) { return HashCombine (HashCombine ((uint32)v.X, (uint32)v.Y), (uint32)v.Z); }
inline uint32 GetTypeHash (const FIntPoint& v) { return HashCombine ((uint32)v.X, (uint32)v.Y); }
inline uint32 GetTypeHash (const FVector& v) { return HashCombine (HashCombine (GetTypeHash (v.X), GetTypeHash (v.Y)), GetTypeHash (v.Z)); }
template <typename K, typename V> inline uint32 GetTypeHash (const TPair<K, V>& p) { return HashCombine (GetTypeHash (p.Key), GetTypeHash (p.Value)); }
template <typename E, typename = std::enable_if_t<std::is_enum_v<E>>> inline uint32 GetTypeHash (E e) { return (uint32)e; }

struct FUEHasher { template <typename K> size_t operator() (const K& k) const { return GetTypeHash (k); } };
struct FKeyEqual { template <typename K> bool operator() (const K& a, const K& b) const { return a == b; } };

// insertion-ordered, until something is removed
template <typename K, typename V, typename... X>
class TMap
{
public:
	typedef TPair<K, V> ElementType;
private:
	std::vector<ElementType> E;
	std::unordered_map<K, size_t, FUEHasher, FKeyEqual> I;
	void Reindex () { I.clear (); for (size_t i = 0; i < E.size (); i++) I[E[i].Key] = i; }
public:
	TMap () {}
	TMap (std::initializer_list<ElementType> l) { for (const ElementType& e : l) Add (e.Key, e.Value); }
	int32 Num () const { return (int32)E.size (); }
	bool IsEmpty () const { return E.empty (); }
	void Empty (int32 = 0) { E.clear (); I.clear (); }
	void Reset () { E.clear (); I.clear (); }
	void Reserve (int32 n) { E.reserve (n); I.reserve (n); }
	V& Add (const K& k, const V& v) { auto it = I.find (k); if (it != I.end ()) { E[it->second].Value = v; return E[it->second].Value; } I[k] = E.size (); E.emplace_back (k, v); return E.back ().Value; }
	V& Add (const K& k, V&& v) { auto it = I.find (k); if (it != I.end ()) { E[it->second].Value = std::move (v); return E[it->second].Value; } I[k] = E.size (); E.emplace_back (k, std::move (v)); return E.back ().Value; }
	V& Add (const K& k) { return FindOrAdd (k); }
	V& Add (const ElementType& p) { return Add (p.Key, p.Value); }
	template <typename... A> V& Emplace (const K& k, A&&... a) { return Add (k, V (std::forward<A> (a)...)); }
	V& FindOrAdd (const K& k) { auto it = I.find (k); if (it != I.end ()) return E[it->second].Value; I[k] = E.size (); E.emplace_back (k, V ()); return E.back ().Value; }
	V& FindOrAdd (const K& k, const V& v) { auto it = I.find (k); if (it != I.end ()) return E[it->second].Value; I[k] = E.size (); E.emplace_back (k, v); return E.back ().Value; }
	V* Find (const K& k) { auto it = I.find (k); return it == I.end () ? nullptr : &E[it->second].Value; }
	const V* Find (const K& k) const { auto it = I.find (k); return it == I.end () ? nullptr : &E[it->second].Value; }
	V FindRef (const K& k) const { const V* v = Find (k); return v ? *v : V (); }
	V& FindChecked (const K& k) { return *Find (k); }
	const V& FindChecked (const K& k) const { return *Find (k); }
	const K* FindKey (const V& v) const { for (const ElementType& e : E) if (e.Value == v) return &e.Key; return nullptr; }
	bool Contains (const K& k) const { return I.find (k) != I.end (); }
	int32 Remove (const K& k)
	{
		auto it = I.find (k);
		if (it == I.end ()) return 0;
		E.erase (E.begin () + it->second);
		Reindex ();
		return 1;
	}
	bool RemoveAndCopyValue (const K& k, V& out) { V* v = Find (k); if (!v) return false; out = std::move (*v); Remove (k); return true; }
	V FindAndRemoveChecked (const K& k) { V v = std::move (*Find (k)); Remove (k); return v; }
	V& operator[] (const K& k) { return *Find (k); }
	const V& operator[] (const K& k) const { return *Find (k); }
	template <typename P> void KeySort (const P& p) { std::stable_sort (E.begin (), E.end (), [&] (const ElementType& a, const ElementType& b) { return p (a.Key, b.Key); }); Reindex (); }
	template <typename P> void ValueSort (const P& p) { std::stable_sort (E.begin (), E.end (), [&] (const ElementType& a, const ElementType& b) { return p (a.Value, b.Value); }); Reindex (); }
	int32 GetKeys (TArray<K>& out) const { out.Reset (); for (const ElementType& e : E) out.Add (e.Key); return out.Num (); }
	void GenerateKeyArray (TArray<K>& out) const { GetKeys (out); }
	void GenerateValueArray (TArray<V>& out) const { out.Reset (); for (const ElementType& e : E) out.Add (e.Value); }
	void Append (const TMap& o) { for (const ElementType& e : o.E) Add (e.Key, e.Value); }
	ElementType* begin () { return E.data (); }
	ElementType* end () { return E.data () + E.size (); }
	const ElementType* begin () const { return E.data (); }
	const ElementType* end () const { return E.data () + E.size (); }
	bool operator== (const TMap& o) const
	{
		if (Num () != o.Num ()) return false;
		for (const ElementType& e : E) { const V* v = o.Find (e.Key); if (!v || !(*v == e.Value)) return false; }
		return true;
	}
	// iteration that may remove the element it's at
	class TIterator
	{
		TMap& M;
		size_t i;
		bool removed = false;
	public:
		TIterator (TMap& m) : M (m), i (0) {}
		explicit operator bool () const { return i < M.E.size (); }
		void operator++ () { if (!removed) i++; removed = false; }
		ElementType& operator* () const { return M.E[i]; }
		ElementType* operator-> () const { return &M.E[i]; }
		K& Key () const { return M.E[i].Key; }
		V& Value () const { return M.E[i].Value; }
		void RemoveCurrent () { M.E.erase (M.E.begin () + i); M.Reindex (); removed = true; }
	};
	TIterator CreateIterator () { return TIterator (*this); }
};

template <typename T, typename... X>
class TSet
{
	std::vector<T> E;
	std::unordered_map<T, size_t, FUEHasher, FKeyEqual> I;
	void Reindex () { I.clear (); for (size_t i = 0; i < E.size (); i++) I[E[i]] = i; }
public:
	typedef T ElementType;
	TSet () {}
	TSet (std::initializer_list<T> l) { for (const T& t : l) Add (t); }
	explicit TSet (const TArray<T>& a) { for (const T& t : a) Add (t); }
	explicit TSet (TArrayView<const T> a) { for (const T& t : a) Add (t); }
	int32 Num () const { return (int32)E.size (); }
	bool IsEmpty () const { return E.empty (); }
	void Empty (int32 = 0) { E.clear (); I.clear (); }
	void Reset () { E.clear (); I.clear (); }
	void Reserve (int32 n) { E.reserve (n); I.reserve (n); }
	void Add (const T& t, bool* already = nullptr)
	{
		bool had = I.find (t) != I.end ();
		if (already) *already = had;
		if (!had) { I[t] = E.size (); E.push_back (t); }
	}
	void Emplace (const T& t) { Add (t); }
	bool Contains (const T& t) const { return I.find (t) != I.end (); }
	const T* Find (const T& t) const { auto it = I.find (t); return it == I.end () ? nullptr : &E[it->second]; }
	T* Find (const T& t) { auto it = I.find (t); return it == I.end () ? nullptr : &E[it->second]; }
	int32 Remove (const T& t)
	{
		auto it = I.find (t);
		if (it == I.end ()) return 0;
		E.erase (E.begin () + it->second);
		Reindex ();
		return 1;
	}
	void Append (const TSet& o) { for (const T& t : o.E) Add (t); }
	void Append (const TArray<T>& o) { for (const T& t : o) Add (t); }
	void Append (TArrayView<const T> o) { for (const T& t : o) Add (t); }
	TArray<T> Array () const { TArray<T> a; for (const T& t : E) a.Add (t); return a; }
	TSet Intersect (const TSet& o) const { TSet r; for (const T& t : E) if (o.Contains (t)) r.Add (t); return r; }
	TSet Union (const TSet& o) const { TSet r (*this); r.Append (o); return r; }
	TSet Difference (const TSet& o) const { TSet r; for (const T& t : E) if (!o.Contains (t)) r.Add (t); return r; }
	bool Includes (const TSet& o) const { for (const T& t : o.E) if (!Contains (t)) return false; return true; }
	template <typename P> void Sort (const P& p) { std::sort (E.begin (), E.end (), p); Reindex (); }
	const T* begin () const { return E.data (); }
	const T* end () const { return E.data () + E.size (); }
	bool operator== (const TSet& o) const { return Num () == o.Num () && Includes (o); }
	class TIterator
	{
		TSet& M;
		size_t i;
		bool removed = false;
	public:
		TIterator (TSet& m) : M (m), i (0) {}
		explicit operator bool () const { return i < M.E.size (); }
		void operator++ () { if (!removed) i++; removed = false; }
		const T& operator* () const { return M.E[i]; }
		const T* operator-> () const { return &M.E[i]; }
		void RemoveCurrent () { M.E.erase (M.E.begin () + i); M.Reindex (); removed = true; }
	};
	TIterator CreateIterator () { return TIterator (*this); }
};

/*
==============================================================================

OPTIONALS, SMART POINTERS AND FUNCTIONS

==============================================================================
*/

struct FNullOpt { explicit constexpr FNullOpt (int) {} };
inline constexpr FNullOpt NullOpt (0);

template <typename T>
class TOptional
{
	std::optional<T> O;
public:
	TOptional () {}
	TOptional (FNullOpt) {}
	TOptional (const T& v) : O (v) {}
	TOptional (T&& v) : O (std::move (v)) {}
	template <typename... A> explicit TOptional (std::in_place_t, A&&... a) : O (std::in_place, std::forward<A> (a)...) {}
	TOptional& operator= (const T& v) { O = v; return *this; }
	TOptional& operator= (T&& v) { O = std::move (v); return *this; }
	TOptional& operator= (FNullOpt) { O.reset (); return *this; }
	bool IsSet () const { return O.has_value (); }
	explicit operator bool () const { return O.has_value (); }
	T& GetValue () { return *O; }
	const T& GetValue () const { return *O; }
	const T& Get (const T& def) const { return O ? *O : def; }
	T* GetPtrOrNull () { return O ? &*O : nullptr; }
	const T* GetPtrOrNull () const { return O ? &*O : nullptr; }
	T* operator-> () { return &*O; }
	const T* operator-> () const { return &*O; }
	T& operator* () { return *O; }
	const T& operator* () const { return *O; }
	void Reset () { O.reset (); }
	template <typename... A> T& Emplace (A&&... a) { O.emplace (std::forward<A> (a)...); return *O; }
	bool operator== (const TOptional& o) const { return O == o.O; }
	bool operator!= (const TOptional& o) const { return !(O == o.O); }
};

template <typename T>
class TUniquePtr : public std::unique_ptr<T>
{
	using B = std::unique_ptr<T>;
public:
	TUniquePtr () {}
	TUniquePtr (std::nullptr_t) {}
	explicit TUniquePtr (T* p) : B (p) {}
	TUniquePtr (B&& b) : B (std::move (b)) {}
	template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>> TUniquePtr (TUniquePtr<U>&& o) : B (std::move (o)) {}
	TUniquePtr (TUniquePtr&&) noexcept = default;
	TUniquePtr& operator= (TUniquePtr&&) noexcept = default;
	template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>> TUniquePtr& operator= (TUniquePtr<U>&& o) { B::operator= (std::move (o)); return *this; }
	TUniquePtr& operator= (std::nullptr_t) { B::reset (); return *this; }
	bool IsValid () const { return B::get () != nullptr; }
	T* Get () const { return B::get (); }
	void Reset (T* p = nullptr) { B::reset (p); }
	T* Release () { return B::release (); }
};
template <typename T, typename... A> inline TUniquePtr<T> MakeUnique (A&&... a) { return TUniquePtr<T> (new T (std::forward<A> (a)...)); }

namespace ESPMode { enum Type { NotThreadSafe, ThreadSafe }; }
template <typename T, ESPMode::Type M = ESPMode::ThreadSafe> class TSharedRef;
template <typename T, ESPMode::Type M = ESPMode::ThreadSafe>
class TSharedPtr
{
public:
	std::shared_ptr<T> P;
	TSharedPtr () {}
	TSharedPtr (std::nullptr_t) {}
	explicit TSharedPtr (T* p) : P (p) {}
	TSharedPtr (std::shared_ptr<T> p) : P (std::move (p)) {}
	template <typename U, ESPMode::Type M2, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>> TSharedPtr (const TSharedPtr<U, M2>& o) : P (o.P) {}
	template <typename U, ESPMode::Type M2, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>> TSharedPtr (const TSharedRef<U, M2>& o);
	bool IsValid () const { return P != nullptr; }
	explicit operator bool () const { return P != nullptr; }
	T* Get () const { return P.get (); }
	T* operator-> () const { return P.get (); }
	T& operator* () const { return *P; }
	void Reset () { P.reset (); }
	TSharedRef<T, M> ToSharedRef () const;
	bool operator== (const TSharedPtr& o) const { return P == o.P; }
	bool operator!= (const TSharedPtr& o) const { return P != o.P; }
	bool operator== (std::nullptr_t) const { return P == nullptr; }
	bool operator!= (std::nullptr_t) const { return P != nullptr; }
};
template <typename T, ESPMode::Type M>
class TSharedRef
{
public:
	std::shared_ptr<T> P;
	explicit TSharedRef (std::shared_ptr<T> p) : P (std::move (p)) {}
	template <typename U, ESPMode::Type M2, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>> TSharedRef (const TSharedRef<U, M2>& o) : P (o.P) {}
	T* operator-> () const { return P.get (); }
	T& operator* () const { return *P; }
	T& Get () const { return *P; }
	bool IsValid () const { return P != nullptr; }
	TSharedPtr<T, M> ToSharedPtr () const { return TSharedPtr<T, M> (P); }
	bool operator== (const TSharedRef& o) const { return P == o.P; }
};
template <typename T, ESPMode::Type M> template <typename U, ESPMode::Type M2, typename>
inline TSharedPtr<T, M>::TSharedPtr (const TSharedRef<U, M2>& o) : P (o.P) {}
template <typename T, ESPMode::Type M> inline TSharedRef<T, M> TSharedPtr<T, M>::ToSharedRef () const { return TSharedRef<T, M> (P); }
template <typename T, ESPMode::Type M = ESPMode::ThreadSafe, typename... A> inline TSharedRef<T, M> MakeShared (A&&... a) { return TSharedRef<T, M> (std::make_shared<T> (std::forward<A> (a)...)); }
template <typename T, ESPMode::Type M = ESPMode::ThreadSafe> inline TSharedRef<T, M> MakeShareable (T* p) { return TSharedRef<T, M> (std::shared_ptr<T> (p)); }
template <typename T, ESPMode::Type M = ESPMode::ThreadSafe>
class TWeakPtr
{
	std::weak_ptr<T> W;
public:
	TWeakPtr () {}
	TWeakPtr (const TSharedPtr<T, M>& p) : W (p.P) {}
	TWeakPtr (const TSharedRef<T, M>& p) : W (p.P) {}
	TSharedPtr<T, M> Pin () const { return TSharedPtr<T, M> (W.lock ()); }
	bool IsValid () const { return !W.expired (); }
	void Reset () { W.reset (); }
};

template <typename F> using TFunction = std::function<F>;
template <typename F> using TFunctionRef = std::function<F>;

template <typename T, int N> struct TStaticArray
{
	T A[N] {};
	T& operator[] (int32 i) { return A[i]; }
	const T& operator[] (int32 i) const { return A[i]; }
	static constexpr int32 Num () { return N; }
	T* begin () { return A; }
	T* end () { return A + N; }
	const T* begin () const { return A; }
	const T* end () const { return A + N; }
};

/*
==============================================================================

MEMORY, RANDOM NUMBERS, LOGGING

==============================================================================
*/

struct FMemory
{
	static void* Memcpy (void* d, const void* s, SIZE_T n) { return std::memcpy (d, s, n); }
	static void* Memmove (void* d, const void* s, SIZE_T n) { return std::memmove (d, s, n); }
	static void* Memset (void* d, uint8 v, SIZE_T n) { return std::memset (d, v, n); }
	static void* Memzero (void* d, SIZE_T n) { return std::memset (d, 0, n); }
	template <typename T> static void Memzero (T& d) { std::memset ((void*)&d, 0, sizeof (T)); }
	static int32 Memcmp (const void* a, const void* b, SIZE_T n) { return std::memcmp (a, b, n); }
	static void* Malloc (SIZE_T n, uint32 = 0) { return std::malloc (n); }
	static void* Realloc (void* p, SIZE_T n, uint32 = 0) { return std::realloc (p, n); }
	static void Free (void* p) { std::free (p); }
};

// a linear congruential stream, so the bots draw the same numbers
struct FRandomStream
{
	int32 InitialSeed = 0;
	mutable int32 Seed = 0;
	FRandomStream () {}
	FRandomStream (int32 s) : InitialSeed (s), Seed (s) {}
	void Initialize (int32 s) { InitialSeed = Seed = s; }
	void Reset () const { Seed = InitialSeed; }
	int32 GetInitialSeed () const { return InitialSeed; }
	int32 GetCurrentSeed () const { return Seed; }
	void GenerateNewSeed () { Initialize (std::rand ()); }
	void MutateSeed () const { Seed = (int32)((uint32)Seed * 196314165U + 907633515U); }
	float GetFraction () const
	{
		MutateSeed ();
		uint32 bits = 0x3F800000U | ((uint32)Seed >> 9);
		float f;
		std::memcpy (&f, &bits, 4);
		return f - 1.0f;
	}
	uint32 GetUnsignedInt () const { MutateSeed (); return (uint32)Seed; }
	float FRand () const { return GetFraction (); }
	int32 RandHelper (int32 a) const { return a > 0 ? FMath::Min (FMath::TruncToInt (GetFraction () * (float)a), a - 1) : 0; }
	int32 RandRange (int32 lo, int32 hi) const { return lo + RandHelper (hi - lo + 1); }
	float FRandRange (float lo, float hi) const { return lo + (hi - lo) * FRand (); }
	FVector GetUnitVector () const
	{
		FVector r;
		double l;
		do { r = FVector (FRand () * 2 - 1, FRand () * 2 - 1, FRand () * 2 - 1); l = r.SizeSquared (); } while (l > 1.0 || l < UE_KINDA_SMALL_NUMBER);
		return r.GetUnsafeNormal ();
	}
	FVector VRand () const { return GetUnitVector (); }
};

namespace ELogVerbosity { enum Type { NoLogging, Fatal, Error, Warning, Display, Log, Verbose, VeryVerbose, All }; }
struct FLogCategoryBase { const char* Name; };
extern FLogCategoryBase LogTemp;
void CoreLogWrite (const FLogCategoryBase& category, ELogVerbosity::Type verbosity, const FString& text);
#define UE_LOG(Category, Verbosity, Format, ...) CoreLogWrite (Category, ELogVerbosity::Verbosity, FString::Printf (Format, ##__VA_ARGS__))
#define DECLARE_LOG_CATEGORY_EXTERN(Name, a, b) extern FLogCategoryBase Name;
#define DEFINE_LOG_CATEGORY(Name) FLogCategoryBase Name = {#Name};
#define DEFINE_LOG_CATEGORY_STATIC(Name, a, b) static FLogCategoryBase Name = {#Name};

#include "CorePlatform.h"
