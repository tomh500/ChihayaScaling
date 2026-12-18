// Nina Toolkit v0.6 | GCC 9 (x64) / C++14 | 单文件数学工具箱
// Ctrl+F: CODING ARENA / MATH LAB / GLOBAL / USER FUNCTIONS / LIBRARY
// 快速使用：solve() 写题；lab() 算数学；NINA_MODE=1 单独运行 lab。
// 编译示例：g++ -std=c++14 -O2 -DNINA_MODE=1 Nina.cpp -o lab
// 0=OI, 1=数学实验, 2=工程, 3=自测；可通过 -D 覆盖下列配置。
// ==================== CONFIG / 运行配置 ====================
#ifndef NINA_MODE
#define NINA_MODE 0
#endif
#ifndef NINA_LOCAL_IO
#define NINA_LOCAL_IO 0
#endif
#ifndef NINA_FAST_IO
#define NINA_FAST_IO 1
#endif
#ifndef NINA_MACROS
#define NINA_MACROS 1
#endif
#ifndef NINA_SYMBOL_X
#define NINA_SYMBOL_X 1 // 预设全局数学自变量 x；同名全局变量冲突时设为 0
#endif
#ifndef NINA_SYMBOL_N
#define NINA_SYMBOL_N 1 // 默认符号下标 n；全局同名变量冲突时设为 0
#endif
#ifndef NINA_MULTI
#define NINA_MULTI 0 // 1: 首个输入为测试组数
#endif
#ifndef NINA_DEBUG
#define NINA_DEBUG (NINA_MODE == 1) // 默认只在数学实验开启 DBG
#endif
#ifndef NINA_INPUT
#define NINA_INPUT 0 // 0: cin; 1: fread 快读（不要混用 cin / scanf）
#endif
#ifndef NINA_STL_OPS
#define NINA_STL_OPS 1 // 容器 cout、+=、集合运算
#endif
#ifndef NINA_MOD
#define NINA_MOD 1000000007LL
#endif
#ifndef NINA_TIME
#define NINA_TIME 0 // 1: stderr 输出运行时间
#endif
#if defined(_WIN32)
#define NINA_WINDOWS 1
#else
#define NINA_WINDOWS 0
#endif
#if defined(__GNUC__) && !defined(__clang__)
#define NINA_GCC 1
#else
#define NINA_GCC 0
#endif
#if __cplusplus < 201402L
#error C++14 or newer required
#endif
#include <algorithm>
#include <cctype>
#include <chrono>
#include <deque>
#include <locale>
#include <stack>
#include <random>
#include <bitset>
#include <array>
#include <cassert>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#if !defined(__SIZEOF_INT128__)
#error This version requires GCC/Clang with 128-bit integer support (x64).
#endif
using namespace std;
using ll = int64_t;
using ull = uint64_t;
using ld = long double;
using i64 = ll;
using u64 = ull;
using i128 = __int128_t;
using u128 = __uint128_t;
using vi = vector<int>;
using vl = vector<ll>;
using pii = pair<int, int>;
using vvi = vector<vi>;
using vvl = vector<vl>;
using vs = vector<string>;
constexpr ld PI = 3.141592653589793238462643383279502884L, EPS = 1e-12L;
constexpr ll INF = numeric_limits<ll>::max() / 4, MOD = NINA_MOD;

namespace nt
{
// ===== API / 数学工具入口（实现位于文件末尾） =====

// 整数运算与数论
string str(i128 x);
ll narrow(i128 x);
ll add(ll a, ll b);
ll mul(ll a, ll b);
ll gcd(ll a, ll b);
ll lcm(ll a, ll b);
ll mod(ll a, ll m);
ll qpow(ll a, ull n);
ll powmod(ll a, ull n, ll m = MOD);
ll isqrt(ll n);
bool square(ll n);
bool prime(ll n);
bool prime_fast(ll n);
vl primes(int n);
vector<pair<ll, int>> factor(ll n);
vl divisors(ll n);
ll floordiv(ll a, ll b);
ll ceildiv(ll a, ll b);
ll invmod(ll a, ll m = MOD);

// 排列组合
ull C(ll n, ll r);
ull P(ll n, ll r);
ull fac(ll n);
vector<vector<ull>> pascal(int n);
ll Cmod(int n, int r, ll m = MOD); // Pascal 递推，任意正模数，O(nr)

struct CombMod
{
    ll m;
    vl f, g;
    CombMod(int n, ll prime_mod = MOD);
    ll C(int n, int r) const;
    ll P(int n, int r) const;
};

// 常用求和公式、欧拉函数与进制位数
ll sumN(ll n);
ll sumSq(ll n);
ll sumCube(ll n);
ull catalan(int n);
ll phi(ll n);
int digits(ll n, int b = 10);
ll sumAP(ll a, ll d, ll n);
ld sumGP(ld a, ld q, ll n);

// 三角函数与浮点比较
ld rad(ld a);
ld deg(ld a);
ld sind(ld a);
ld cosd(ld a);
ld tand(ld a);
bool eq(ld a, ld b, ld eps = EPS);
ld hypot2(ld a, ld b);
ld coslaw(ld a, ld b, ld angle);
ld heron(ld a, ld b, ld c);

// 方程与解析几何
struct Roots
{
    int kind = 0;
    vector<ld> x;
}; // kind=-1 无穷多, 0 无, 1/2 实根数

Roots quad(ld a, ld b, ld c);
pair<ld, ld> linear2(ld a, ld b, ld c, ld d, ld e, ld f);

struct Pt
{
    ld x = 0, y = 0;
    Pt operator+(Pt b) const;
    Pt operator-(Pt b) const;
    Pt operator*(ld k) const;
};

ld dot(Pt a, Pt b);
ld cross(Pt a, Pt b);
ld dist(Pt a, Pt b);
ld norm(Pt a);
ld angle(Pt a, Pt b);
ld area(const vector<Pt>& p);

inline ld circleArea(ld r)
{
    return PI * r * r;
}

inline ld circleLen(ld r)
{
    return 2 * PI * r;
}

inline ld sector(ld r, ld theta)
{
    return r * r * theta / 2;
}

inline ld arc(ld r, ld theta)
{
    return r * theta;
}

inline ld triArea(ld a, ld b, ld theta)
{
    return a * b * sinl(theta) / 2;
}

inline ld sphereVol(ld r)
{
    return 4 * PI * r * r * r / 3;
}

inline ld coneVol(ld r, ld h)
{
    return PI * r * r * h / 3;
}

inline ld cylinderVol(ld r, ld h)
{
    return PI * r * r * h;
}

inline ld logbase(ld x, ld b)
{
    if (x <= 0 || b <= 0 || b == 1)
        throw domain_error("log base");
    return logl(x) / logl(b);
}

ll manhattan(ll x, ll y, ll a, ll b);
ll chebyshev(ll x, ll y, ll a, ll b);
bool in(ll x, ll l, ll r);
bool inside(ll x, ll y, ll n, ll m, ll base = 1);

// 精确分数
struct Rat
{
    ll p, q;
    Rat(ll a = 0, ll b = 1);
    Rat operator+(Rat b) const;
    Rat operator-(Rat b) const;
    Rat operator*(Rat b) const;
    Rat operator/(Rat b) const;
    bool operator==(Rat b) const;
    bool operator<(Rat b) const;
    ld val() const;
};

ostream& operator<<(ostream&, Rat);

// 数列及通项拟合
template <class T> struct Seq
{
    function<T(ll)> f;
    ll base;
    T operator()(ll n) const;
    vector<T> table(ll first, size_t count) const;
    bool contains(T v, ll l, ll r) const;
    pair<bool, ll> find(T v, ll l, ll r) const;
    pair<bool, ll> findMono(T v, ll l, ll r, bool increasing = true) const;
};
template <class F> auto seq(F f, ll base = 1) -> Seq<typename decay<decltype(f(ll{}))>::type>;
Seq<ll> AP(ll a, ll d, ll base = 1);
Seq<ld> GP(ld a, ld q, ll base = 1);
bool inAP(ll v, ll a, ll d);

struct Fit
{
    bool ok = false;
    ld a = 0, k = 0;
    ll base = 1;
    bool geometric = false;

    explicit operator bool() const
    {
        return ok;
    }

    ld operator()(ll n) const;
    string text() const;
    Seq<ld> sequence() const;
};

Fit fitAP(const vector<ld>& v, ll base = 1);
Fit fitGP(const vector<ld>& v, ll base = 1);
vector<vl> diffs(vl v);
ld interp(const vector<ld>& v, ld n, ll base = 1); // Newton 前向插值

// 多项式、符号表达式与微积分
struct Poly
{
    vector<ld> c;
    Poly(initializer_list<ld> v = {0});
    explicit Poly(vector<ld> v);
    ld operator()(ld x) const;
    Poly derivative() const;
    Poly antiderivative(ld k = 0) const;
    ld integrate(ld a, ld b) const;
    string text() const;
};

ostream& operator<<(ostream&, const Poly&);
Poly fitPoly(const vector<ld>& v, ll base = 1);
Poly operator+(Poly a, Poly b);
Poly operator-(Poly a, Poly b);
Poly operator*(Poly a, Poly b);
struct Node;

struct Expr
{
    shared_ptr<const Node> p;
    Expr(ld v = 0);
    explicit Expr(shared_ptr<const Node> p);
    ld operator()(ld x) const;
    Expr operator()(Expr g) const; // f(g)：函数复合
    Expr& operator+=(Expr g);
    Expr& operator-=(Expr g);
    Expr& operator*=(Expr g);
    Expr& operator/=(Expr g);
    Expr derivative() const;
    Expr antiderivative() const;
    ld integrate(ld a, ld b) const;
    string text() const;

    // 对象式数学入口，与旧宏并存。
    Expr d() const;
    Expr prim(ld c = 0) const;
    ld intg(ld a, ld b) const;
    ld ni(ld a, ld b, int steps = 4096) const;
    Expr simp() const;
    Poly poly() const;
    Expr tangent(ld a) const;
    ld root(ld a, ld b, int steps = 100) const;
    vector<ld> table(ld first, size_t count, ld step = 1) const;
};

// 公式型数列：整数下标，long double 项值，默认从 1 开始。
struct MSeq
{
    Expr f;
    ll base;

    MSeq(Expr formula = Expr(0.L), ll first = 1);
    MSeq(ld constant);
    ld operator()(ll index) const;
    ld operator[](ll index) const;
    Expr operator()(Expr index) const; // 只代换通项，调用者负责有效下标
    vector<ld> table(ll first, size_t count) const;
    vector<ld> table(size_t count) const;
    pair<bool, ll> find(ld value, ll l, ll r) const;
    pair<bool, ll> findMono(ld value, ll l, ll r, bool increasing = true) const;
    pair<bool, ll> findNear(ld value, ll l, ll r, ld eps = EPS) const;
    bool contains(ld value, ll l, ll r) const;
    ld sum(ll l, ll r) const;
    ld prod(ll l, ll r) const;
    MSeq delta() const; // a(n+1)-a(n)
    MSeq shift(ll k) const;
    string text() const;
    static MSeq ap(ld a, ld d, ll base = 1);
    static MSeq gp(ld a, ld q, ll base = 1);
    static MSeq fit(const vector<ld>& values, ll base = 1);
};

MSeq operator+(MSeq a, MSeq b);
MSeq operator-(MSeq a, MSeq b);
MSeq operator*(MSeq a, MSeq b);
MSeq operator/(MSeq a, MSeq b);
ostream& operator<<(ostream& out, const MSeq& a);

// 有限求和/连乘表达式：保存区间和通项，可以重复求值。
struct MSum
{
    ll l, r;
    Expr term;
    ld operator()() const;
    string text() const;
};

struct MProd
{
    ll l, r;
    Expr term;
    ld operator()() const;
    string text() const;
};

MSum sigma(ll l, ll r, Expr term);
MProd product(ll l, ll r, Expr term);
ostream& operator<<(ostream& out, const MSum& s);
ostream& operator<<(ostream& out, const MProd& p);

Poly toPoly(Expr e);
Expr simplify(Expr e);
Expr var();
Expr operator+(Expr a, Expr b);
Expr operator-(Expr a, Expr b);
Expr operator-(Expr a);
Expr operator*(Expr a, Expr b);
Expr operator/(Expr a, Expr b);
Expr pow(Expr a, ll n);
Expr pow(Expr a, Expr b); // 实数幂；符号求导要求底数为正

template <class T, typename enable_if<is_floating_point<T>::value, int>::type = 0>
Expr pow(Expr a, T b)
{
    return nt::pow(a, Expr(ld(b)));
}
Expr square(Expr a); // 符号平方；square(ll) 仍为完全平方数判定

template <class T> auto sq(const T& a) -> decltype(a * a)
{
    return a * a;
}
Expr sin(Expr a);
Expr cos(Expr a);
Expr exp(Expr a);
Expr log(Expr a);
ostream& operator<<(ostream&, const Expr&);

// 仅实际的数列对象参与标量运算，不干扰 Expr 或普通数值的运算符。
template <class S, class T,
          typename enable_if<is_same<typename decay<S>::type, MSeq>::value &&
                             is_arithmetic<T>::value, int>::type = 0>
MSeq operator+(const S& a, T b)
{
    return MSeq(a.f + Expr(ld(b)), a.base);
}

template <class T, class S,
          typename enable_if<is_arithmetic<T>::value &&
                             is_same<typename decay<S>::type, MSeq>::value, int>::type = 0>
MSeq operator+(T a, const S& b)
{
    return MSeq(Expr(ld(a)) + b.f, b.base);
}

template <class S, class T,
          typename enable_if<is_same<typename decay<S>::type, MSeq>::value &&
                             is_arithmetic<T>::value, int>::type = 0>
MSeq operator-(const S& a, T b)
{
    return MSeq(a.f - Expr(ld(b)), a.base);
}

template <class T, class S,
          typename enable_if<is_arithmetic<T>::value &&
                             is_same<typename decay<S>::type, MSeq>::value, int>::type = 0>
MSeq operator-(T a, const S& b)
{
    return MSeq(Expr(ld(a)) - b.f, b.base);
}

template <class S, class T,
          typename enable_if<is_same<typename decay<S>::type, MSeq>::value &&
                             is_arithmetic<T>::value, int>::type = 0>
MSeq operator*(const S& a, T b)
{
    return MSeq(a.f * Expr(ld(b)), a.base);
}

template <class T, class S,
          typename enable_if<is_arithmetic<T>::value &&
                             is_same<typename decay<S>::type, MSeq>::value, int>::type = 0>
MSeq operator*(T a, const S& b)
{
    return MSeq(Expr(ld(a)) * b.f, b.base);
}

template <class S, class T,
          typename enable_if<is_same<typename decay<S>::type, MSeq>::value &&
                             is_arithmetic<T>::value, int>::type = 0>
MSeq operator/(const S& a, T b)
{
    return MSeq(a.f / Expr(ld(b)), a.base);
}

template <class T, class S,
          typename enable_if<is_arithmetic<T>::value &&
                             is_same<typename decay<S>::type, MSeq>::value, int>::type = 0>
MSeq operator/(T a, const S& b)
{
    return MSeq(Expr(ld(a)) / b.f, b.base);
}


template <class F> ld diff(F f, ld x, ld h = 1e-5L);
template <class F> ld integral(F f, ld a, ld b, int n = 4096);
template <class F> ld bisect(F f, ld a, ld b, int steps = 100);

// 求和、连乘、统计与容器工具
template <class F> auto sum(ll l, ll r, F f) -> typename decay<decltype(f(ll{}))>::type;
template <class F> auto prod(ll l, ll r, F f) -> typename decay<decltype(f(ll{}))>::type;
template <class F> ll count(ll l, ll r, F f);
template <class T> T sum(const vector<T>& a);
template <class T> vector<T> prefix(const vector<T>& a);
template <class T> T range(const vector<T>& p, size_t l, size_t r);
template <class T> vector<T> uniq(vector<T> a);
template <class T> bool has(const vector<T>& a, const T& v);
template <class T> ll lb(const vector<T>& a, const T& v);
template <class T> ll ub(const vector<T>& a, const T& v);
template <class T> T clamp(T x, T a, T b);
template <class T> vector<T> iota_v(ll n, T first = T{});
template <class T> bool contains(const set<T>& s, const T& x);
template <class K, class V> bool contains(const map<K, V>& s, const K& x);
template <class T> vector<ll> smaller(const vector<T>& a);
template <class T> vector<ll> smaller_fast(const vector<T>& a);
template <class T> void bubble(vector<T>& a);

// 网格与数据结构
vector<vector<int>> magic(int n);
vector<pii> offsets(int r, bool diamond); // true=L1, false=L∞

struct Grid
{
    int n, m, base;
    vector<vector<int>> a;
    Grid(int n, int m, int base = 1);
    bool has(int x, int y) const;
    bool mark(int x, int y, int v = 1);
    int get(int x, int y) const;
    ll count(int v = 0) const;
    void paint(int x, int y, const vector<pii>& off, int v = 1);
};

struct BIT
{
    vector<ll> t;
    explicit BIT(int n);
    void add(int i, ll v);
    ll sum(int i) const;
    ll range(int l, int r) const;
}; // 1-based

struct DSU
{
    vi p, s;
    explicit DSU(int n);
    int find(int x);
    bool unite(int x, int y);
}; // 0-based

// 矩阵与统计
using Mat = vector<vector<ld>>;
Mat matmul(const Mat& a, const Mat& b);
Mat transpose(const Mat& a);
ld det(Mat a);
ld mean(const vector<ld>& a);
ld variance(const vector<ld>& a);
ld median(vector<ld> a);

// 文件操作与路径处理
namespace io
{
bool redirect(const char* a = "input.txt", const char* b = "output.txt");
bool exists(const string& p);
bool isfile(const string& p);
bool isdir(const string& p);
string read(const string& p);
void write(const string& p, const string& s, bool append = false);
string name(const string& p);
string parent(const string& p);
string join(const string& a, const string& b);
ll size(const string& p);
bool rm(const string& p);
bool mv(const string& a, const string& b);
void cp(const string& a, const string& b);
} // namespace io

// C++14 兼容层
namespace compat
{
template <class T> struct Opt
{
    bool ok = false;
    T data{};
    Opt() = default;

    Opt(T v) : ok(true), data(move(v))
    {
    }

    explicit operator bool() const
    {
        return ok;
    }

    T& value()
    {
        if (!ok)
            throw logic_error("empty Opt");
        return data;
    }

    const T& value() const
    {
        if (!ok)
            throw logic_error("empty Opt");
        return data;
    }
};
} // namespace compat

void selftest();
} // namespace nt

// ==================== OI API / 竞赛工具入口 ====================
namespace nt
{
// 普通输出及调试：支持嵌套容器、pair、tuple、128 位整数。
template <class T> string repr(const T& x);

class NinaDebug
{
    ostream* out_;
    bool on_;

public:
    explicit NinaDebug(ostream& out = cerr, bool enabled = true);
    void enable(bool on = true);
    bool enabled() const;
    template <class T> NinaDebug& operator<<(const T& x);
    NinaDebug& operator<<(ostream& (*f)(ostream&));
    NinaDebug& operator<<(ios_base& (*f)(ios_base&));
    template <class... T> void log(int line, const char* names, const T&... x);
    template <class Range> void rows(const Range& a);
};

extern NinaDebug dbg;
extern NinaDebug& dout;

// 输入：NINA_INPUT=0 走 cin，=1 走 fread，cout 始终可用。
namespace input
{
template <class T> bool read(T& x);
template <class T> T read();
template <class T> vector<T> vec(size_t n);
}

// C++20 风格格式化；print / println 为 C++23 风格的简化入口。
template <class... T> string format(const string& pattern, const T&... x);
template <class... T> void print(const string& pattern, const T&... x);
template <class... T> void println(const string& pattern, const T&... x);

// 更新最值，返回是否更新成功。建议使用同类型的操作数。
template <class T, class U> bool chkmax(T& x, const U& y)
{
    T v = static_cast<T>(y);
    if (x < v)
    {
        x = v;
        return true;
    }
    return false;
}

template <class T, class U> bool chkmin(T& x, const U& y)
{
    T v = static_cast<T>(y);
    if (v < x)
    {
        x = v;
        return true;
    }
    return false;
}

// 可变参数模运算：中间值使用 i128，可处理负数和大整数。
struct Mod
{
    ll m;

    explicit Mod(ll mod = MOD) : m(mod)
    {
        if (m <= 0)
            throw domain_error("modulus must be positive");
    }

    ll norm(i128 x) const
    {
        x %= m;
        return ll(x < 0 ? x + m : x);
    }

    template <class... T> ll add(T... x) const
    {
        ll r = 0;
        using Expand = int[];
        (void)Expand{0, (r = norm(i128(r) + norm(x)), 0)...};
        return r;
    }

    template <class... T> ll mul(T... x) const
    {
        ll r = norm(1);
        using Expand = int[];
        (void)Expand{0, (r = norm(i128(r) * norm(x)), 0)...};
        return r;
    }

    template <class... T> ll sub(ll a, T... x) const
    {
        ll r = norm(a);
        using Expand = int[];
        (void)Expand{0, (r = norm(i128(r) - norm(x)), 0)...};
        return r;
    }

    ll pow(ll a, ull n) const
    {
        return powmod(a, n, m);
    }

    ll inv(ll a) const
    {
        return invmod(a, m);
    }
};

const Mod md(NINA_MOD);

template <class T, class... U> T& mdd(T& x, U... v)
{
    x = static_cast<T>(md.add(x, v...));
    return x;
}

template <class T, class... U> T& mmv(T& x, U... v)
{
    x = static_cast<T>(md.sub(x, v...));
    return x;
}

template <class T, class... U> T& mll(T& x, U... v)
{
    x = static_cast<T>(md.mul(x, v...));
    return x;
}

// 计时器；单位毫秒，不自动污染输出。
struct Timer
{
    chrono::steady_clock::time_point start = chrono::steady_clock::now();

    void reset()
    {
        start = chrono::steady_clock::now();
    }

    double ms() const
    {
        return chrono::duration<double, milli>(chrono::steady_clock::now() - start).count();
    }
};

// C++20 容器 contains / erase_if 的轻量替代，线性容器和关联容器分开。
template <class C, class T> auto hasKey(const C& c, const T& x)
    -> decltype(c.find(x), bool())
{
    return c.find(x) != c.end();
}

// vector / array 等线性容器成员判定，复杂度 O(n)。
template <class T, class A, class U> bool hasKey(const vector<T, A>& c, const U& x)
{
    return find(c.begin(), c.end(), x) != c.end();
}

template <class T, size_t N, class U> bool hasKey(const array<T, N>& c, const U& x)
{
    return find(c.begin(), c.end(), x) != c.end();
}

template <class T, class C, class A> bool subset(const set<T, C, A>& a,
                                               const set<T, C, A>& b)
{
    return includes(b.begin(), b.end(), a.begin(), a.end(), b.key_comp());
}

template <class T, class A, class F> size_t eraseIf(vector<T, A>& c, F f)
{
    size_t old = c.size();
    c.erase(remove_if(c.begin(), c.end(), f), c.end());
    return old - c.size();
}

template <class C, class F> size_t eraseKeys(C& c, F f)
{
    size_t old = c.size();
    for (auto it = c.begin(); it != c.end();)
    {
        if (f(*it))
            it = c.erase(it);
        else
            ++it;
    }
    return old - c.size();
}
} // namespace nt


// 运算符声明：实现位于 STL OPS 区域。
#if NINA_STL_OPS
inline ostream& operator<<(ostream& out, i128 x);
inline ostream& operator<<(ostream& out, u128 x);

#define NINA_DECLARE_PRINT(Container) \
    template <class... T> ostream& operator<<(ostream& out, const Container<T...>& x);
NINA_DECLARE_PRINT(vector)
NINA_DECLARE_PRINT(deque)
NINA_DECLARE_PRINT(set)
NINA_DECLARE_PRINT(multiset)
NINA_DECLARE_PRINT(unordered_set)
NINA_DECLARE_PRINT(unordered_multiset)
NINA_DECLARE_PRINT(map)
NINA_DECLARE_PRINT(multimap)
NINA_DECLARE_PRINT(unordered_map)
NINA_DECLARE_PRINT(unordered_multimap)
NINA_DECLARE_PRINT(pair)
NINA_DECLARE_PRINT(tuple)
NINA_DECLARE_PRINT(stack)
NINA_DECLARE_PRINT(queue)
NINA_DECLARE_PRINT(priority_queue)
#undef NINA_DECLARE_PRINT

template <class T, size_t N> ostream& operator<<(ostream& out, const array<T, N>& x);

#define NINA_DECLARE_APPEND(Container) \
    template <class T, class... A> Container<T, A...>& \
    operator+=(Container<T, A...>& c, const typename Container<T, A...>::value_type& x);
NINA_DECLARE_APPEND(vector)
NINA_DECLARE_APPEND(deque)
NINA_DECLARE_APPEND(stack)
NINA_DECLARE_APPEND(queue)
NINA_DECLARE_APPEND(priority_queue)
NINA_DECLARE_APPEND(set)
NINA_DECLARE_APPEND(multiset)
NINA_DECLARE_APPEND(unordered_set)
NINA_DECLARE_APPEND(unordered_multiset)
#undef NINA_DECLARE_APPEND

template <class T, class C, class A> set<T, C, A> operator|(const set<T, C, A>& a,
                                                           const set<T, C, A>& b);
template <class T, class C, class A> set<T, C, A> operator&(const set<T, C, A>& a,
                                                           const set<T, C, A>& b);
template <class T, class C, class A> set<T, C, A> operator-(const set<T, C, A>& a,
                                                           const set<T, C, A>& b);
template <class T, class C, class A> set<T, C, A> operator^(const set<T, C, A>& a,
                                                           const set<T, C, A>& b);
template <class T, class C, class A> set<T, C, A>& operator-=(set<T, C, A>& a, const T& x);
#endif

using namespace nt;

// 数学函数像变量一样声明，x 是默认符号自变量。
using mfuc = nt::Expr;
using mseq = nt::MSeq;
using msum = nt::MSum;
using mprod = nt::MProd;
using mpoly = nt::Poly;
using mrat = nt::Rat;
using mmat = nt::Mat;
using mpoint = nt::Pt;
namespace sym
{
const mfuc x = nt::var();
const mfuc n = nt::var(); // 同一单变量引擎，按数列语境解释为整数下标
}
#if NINA_SYMBOL_X
using sym::x;
#endif
#if NINA_SYMBOL_N
using sym::n;
#endif

#if NINA_MACROS
// 宏只在合法 C++ token 范围内造数学语法；表达式内部可使用自定义下标。
// 容器及常用缩写
#define ALL(a) (a).begin(), (a).end()
#define SZ(a) static_cast<ll>((a).size())
#define PB push_back
#define FST first
#define SND second
#define NL '\n'

// 循环
#define REP(i, n) for (ll i = 0, nina_end_##i = (n); i < nina_end_##i; ++i)
#define FOR(i, l, r) \
    for (ll i = (l), nina_end_##i = (r), nina_more_##i = 1; nina_more_##i && i <= nina_end_##i; \
         i == nina_end_##i ? (void)(nina_more_##i = 0) : (void)++i)
#define ROF(i, r, l) \
    for (ll i = (r), nina_end_##i = (l), nina_more_##i = 1; nina_more_##i && i >= nina_end_##i; \
         i == nina_end_##i ? (void)(nina_more_##i = 0) : (void)--i)

// 数学求和、连乘与计数
#define SUM(i, l, r, e) \
    (::nt::sum((l), (r), \
               [&](ll i) \
               { \
                   return (e); \
               }))
#define PROD(i, l, r, e) \
    (::nt::prod((l), (r), \
                [&](ll i) \
                { \
                    return (e); \
                }))
#define CNT(i, l, r, e) \
    (::nt::count((l), (r), \
                 [&](ll i) \
                 { \
                     return bool(e); \
                 }))
#define SUM64(i, l, r, e) SUM(i, l, r, static_cast<ll>(e))
#define SUM128(i, l, r, e) SUM(i, l, r, static_cast<i128>(e))

// 数列、函数与表达式
#define SEQ(name, b, e) \
    auto name = ::nt::seq( \
        [=](ll n) \
        { \
            return (e); \
        }, \
        (b))
#define SEQVAR(name, i, b, e) \
    auto name = ::nt::seq( \
        [=](ll i) \
        { \
            return (e); \
        }, \
        (b))
#define FN(name, x, e) \
    auto name = [=](ld x) \
    { \
        return (e); \
    }
#define VAR(x) auto x = ::nt::var()
#define EXPR(name, e) ::nt::Expr name = (e)
#define POLY(name, ...) ::nt::Poly name({__VA_ARGS__})

// 微积分
#define D(f) ((f).derivative())
#define DERIV(f) D(f)
#define INT(f, a, b) ((f).integrate((a), (b)))
#define INTEGRAL(f, a, b) INT(f, a, b)
#define PRIM(f) ((f).antiderivative())
#define ND(f, x) (::nt::diff((f), (x)))
#define NI(f, a, b) (::nt::integral((f), (a), (b)))

// 数列计算与组合计数
#define TERM(a, n) ((a)(n))
#define TABLE(a, b, n) ((a).table((b), (n)))
#define HAS(a, v, l, r) ((a).contains((v), (l), (r)))
#define COMB(n, r) (::nt::C((n), (r)))
#define PERM(n, r) (::nt::P((n), (r)))

// 幂、数学别名与调试
#define SQ(x) (::nt::qpow((x), 2))
#define POW(x, n) (::nt::qpow((x), (n)))
#define POWM(x, n, m) (::nt::powmod((x), (n), (m)))
#define SIGMA(i, l, r, e) SUM(i, l, r, e)
#define PI_PROD(i, l, r, e) PROD(i, l, r, e)
#define C64(n, r) (::nt::C((n), (r)))
#define AS_POLY(f) (::nt::toPoly((f)))
#define SIMP(f) (::nt::simplify((f)))
#define IFF(c, a, b) ((c) ? (a) : (b))
#define IND(c) (static_cast<ll>(bool(c)))
// 竞赛、调试和格式化快捷入口
#define RI (::nt::input::read<int>())
#define RL (::nt::input::read<ll>())
#define RU (::nt::input::read<ull>())
#define R128 (::nt::input::read<i128>())
#define RD (::nt::input::read<double>())
#define RLD (::nt::input::read<ld>())
#define RS (::nt::input::read<string>())
#define RC (::nt::input::read<char>())
#define RV(T, n) (::nt::input::vec<T>(n))
#define READ(x) (::nt::input::read(x))
#define CHMAX(x, y) (::nt::chkmax((x), (y)))
#define CHMIN(x, y) (::nt::chkmin((x), (y)))
#define MADD(...) (::nt::md.add(__VA_ARGS__))
#define MSUB(...) (::nt::md.sub(__VA_ARGS__))
#define MMUL(...) (::nt::md.mul(__VA_ARGS__))
#define IN(x, a) (::nt::hasKey((a), (x)))
#define SUBSET(a, b) (::nt::subset((a), (b)))
#define FMT(...) (::nt::format(__VA_ARGS__))
#define PRINT(...) (::nt::print(__VA_ARGS__))
#define PRINTLN(...) (::nt::println(__VA_ARGS__))
#if NINA_DEBUG
#define DBG(...) (::nt::dbg.log(__LINE__, #__VA_ARGS__, __VA_ARGS__))
#define DBGM(a) (::nt::dbg.rows(a))
#define PROBE(...) \
    do \
    { \
        __VA_ARGS__; \
    } while (false)
#else
#define DBG(...) ((void)0)
#define DBGM(a) ((void)0)
#define PROBE(...) ((void)0)
#endif
#if defined(__GNUC__) || defined(__clang__)
#define LIKELY(x) (__builtin_expect(!!(x), 1))
#define UNLIKELY(x) (__builtin_expect(!!(x), 0))
#else
#define LIKELY(x) (!!(x))
#define UNLIKELY(x) (!!(x))
#endif
#endif

// ==================== GLOBAL / 全局变量 ====================
// int n, m;
// vl a;
int TC = 1; // 当前测试组编号（从 1 开始）
int TCS = 1;

// ==================== DECL / 用户函数前置声明 ====================
void init();
void solve();
void lab();
void user_func();
int app(int argc, char** argv);

void solve() {
    int n, m, p, x, y;
    cin >> n >> m >> p;

    DSU dsu(n + 1);

    REP(i, m) {
        cin >> x >> y;
        dsu.unite(x, y);
    }

    REP(i, p) {
        cin >> x >> y;
        cout << (dsu.find(x) == dsu.find(y)
                 ? "Yes" : "No") << '\n';
    }
}

// ==================== MATH LAB / 数学实验区 ====================
void lab()
{
    // NINA_MODE=1：独立运行数学实验，不影响 solve()。
#if !NINA_SYMBOL_X
    const mfuc x = nt::var();
#endif
#if !NINA_SYMBOL_N
    const mfuc n = nt::var();
#endif
    mfuc f = 3 * square(x) + 2 * x + 1;
    mseq a = 2 + 3 * (n - 1);
    msum S = sigma(1, 5, square(n));

    cout << "f(3) = " << f(3) << '\n';
    cout << "f'(x) = " << f.d().poly() << '\n';
    cout << "a(6) = " << a(6) << '\n';
    cout << "table = " << repr(a.table(4, 5)) << '\n';
    cout << S << " = " << S() << '\n';
}

// ==================== MAIN / 程序入口 ====================
#if defined(NINA_NO_MAIN)
// 由独立的数学验证程序提供入口，原来的单文件运行方式保持不变。
#elif NINA_MODE == 2
auto main(int argc, char** argv) -> int
{
    return app(argc, argv);
}
#else
auto main() -> int
{
#if NINA_LOCAL_IO
    if (!nt::io::redirect())
        return 1;
#endif
#if NINA_FAST_IO
    ios::sync_with_stdio(false);
    cin.tie(nullptr);
#endif
#if NINA_TIME
    Timer timer;
#endif
#if NINA_MODE == 1
    lab();
#elif NINA_MODE == 3
    nt::selftest();
#elif NINA_MODE == 0
    init();
#if NINA_MULTI
    if (!nt::input::read(TCS) || TCS < 0)
        return 1;
#endif
    for (ll i = 1; i <= TCS; ++i)
    {
        TC = int(i);
        solve();
    }
#else
#error Invalid NINA_MODE
#endif
#if NINA_TIME
    cerr << "[Nina] " << timer.ms() << " ms\n";
#endif
    return 0;
}
#endif

// ==================== USER FUNCTIONS / 自定义函数 ====================
void init()
{
    // TODO: 只执行一次的预处理。
}

void user_func()
{
    // TODO: 实现自己的辅助函数。
}

int app(int argc, char** argv)
{
    // 工程入口；argc 包括程序名。
    for (int i = 1; i < argc; ++i)
        cout << argv[i] << '\n';
    return 0;
}

// ==================== DEBUG / 调试与递归输出实现 ====================
namespace nt
{
namespace detail
{
template <class...> using Void = void;

template <class T, class = void> struct IsRange : false_type
{
};

template <class T> struct IsRange<T, Void<decltype(std::begin(declval<const T&>())),
                                         decltype(std::end(declval<const T&>()))>> : true_type
{
};

template <class T> struct IsInt : integral_constant<bool,
    is_integral<T>::value || is_same<T, i128>::value || is_same<T, u128>::value>
{
};

inline string uintText(u128 x, unsigned base = 10, bool upper = false)
{
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    string s;

    do
    {
        s += digits[unsigned(x % base)];
        x /= base;
    } while (x);

    reverse(s.begin(), s.end());
    return s;
}

// 递归输出：字符串按字符串处理，容器按元素处理。
struct Printer
{
    ostream& out;

    void put(const string& s)
    {
        out << s;
    }

    void put(const char* s)
    {
        out << (s ? s : "(null)");
    }

    void put(char* s)
    {
        put(static_cast<const char*>(s));
    }

    template <size_t N> void put(const char (&s)[N])
    {
        out.write(s, N && s[N - 1] == '\0' ? N - 1 : N);
    }

    void put(i128 x)
    {
        out << nt::str(x);
    }

    void put(u128 x)
    {
        out << uintText(x);
    }

    template <class A, class B> void put(const pair<A, B>& p)
    {
        out << '(';
        put(p.first);
        out << ", ";
        put(p.second);
        out << ')';
    }

    template <class... T, size_t... I>
    void tuplePut(const tuple<T...>& t, index_sequence<I...>)
    {
        out << '(';
        size_t k = 0;
        using Expand = int[];
        (void)Expand{0, ((void)(out << (k++ ? ", " : "")),
                        put(get<I>(t)), 0)...};
        out << ')';
        (void)k;
        (void)t;
    }

    template <class... T> void put(const tuple<T...>& t)
    {
        tuplePut(t, index_sequence_for<T...>{});
    }

    template <class T> typename enable_if<IsRange<T>::value>::type put(const T& v)
    {
        out << '{';
        bool first = true;

        for (const auto& x : v)
        {
            if (!first)
                out << ", ";
            first = false;
            put(x);
        }

        out << '}';
    }

    template <class T> typename enable_if<!IsRange<T>::value>::type put(const T& x)
    {
        out << x;
    }

    // 适配器没有迭代器，调试时复制再弹出，不修改原对象。
    template <class Q, class F> void adapter(Q q, F front)
    {
        out << '{';
        bool first = true;

        while (!q.empty())
        {
            if (!first)
                out << ", ";
            first = false;
            put(front(q));
            q.pop();
        }

        out << '}';
    }

    template <class T, class C> void put(const stack<T, C>& q)
    {
        adapter(q, [](const stack<T, C>& v) -> const T& { return v.top(); });
    }

    template <class T, class C> void put(const queue<T, C>& q)
    {
        adapter(q, [](const queue<T, C>& v) -> const T& { return v.front(); });
    }

    template <class T, class C, class P> void put(const priority_queue<T, C, P>& q)
    {
        adapter(q, [](const priority_queue<T, C, P>& v) -> const T& { return v.top(); });
    }
};
} // namespace detail

// 将任意受支持的数学对象、容器转换为可读文本。
template <class T> string repr(const T& x)
{
    ostringstream out;
    detail::Printer{out}.put(x);
    return out.str();
}

NinaDebug::NinaDebug(ostream& out, bool enabled) : out_(&out), on_(enabled)
{
}

void NinaDebug::enable(bool on)
{
    on_ = on;
}

bool NinaDebug::enabled() const
{
    return on_;
}

template <class T> NinaDebug& NinaDebug::operator<<(const T& x)
{
    if (on_)
        detail::Printer{*out_}.put(x);
    return *this;
}

NinaDebug& NinaDebug::operator<<(ostream& (*f)(ostream&))
{
    if (on_)
        f(*out_);
    return *this;
}

NinaDebug& NinaDebug::operator<<(ios_base& (*f)(ios_base&))
{
    if (on_)
        f(*out_);
    return *this;
}

template <class... T> void NinaDebug::log(int line, const char* names, const T&... x)
{
    if (!on_)
        return;

    *out_ << "[L" << line << "] " << names << " = ";
    size_t k = 0;
    using Expand = int[];
    (void)Expand{0, ((void)(*out_ << (k++ ? " | " : "")),
                    detail::Printer{*out_}.put(x), 0)...};
    *out_ << '\n';
    (void)k;
}

template <class Range> void NinaDebug::rows(const Range& a)
{
    if (!on_)
        return;

    for (const auto& row : a)
    {
        detail::Printer{*out_}.put(row);
        *out_ << '\n';
    }
}

// dbg 默认走 stderr；关闭 DBG 宏可完全不求值。
NinaDebug dbg(cerr, NINA_DEBUG != 0);
NinaDebug& dout = dbg;

// ==================== FAST INPUT / 输入实现 ====================
// 普通输入和 fread 快读共享短入口；不要混用两种 stdin 读法。
namespace input
{
class Reader
{
    char buf_[1 << 16];
    size_t pos_ = 0, end_ = 0;

    int get()
    {
        if (pos_ == end_)
        {
            end_ = fread(buf_, 1, sizeof buf_, stdin);
            pos_ = 0;
            if (!end_)
                return EOF;
        }
        return static_cast<unsigned char>(buf_[pos_++]);
    }

public:
    bool character(char& c)
    {
        int ch;
        do
        {
            ch = get();
        } while (ch != EOF && isspace(ch));
        if (ch == EOF)
            return false;
        c = char(ch);
        return true;
    }

    bool token(string& s)
    {
        s.clear();
        int ch;

        do
        {
            ch = get();
        } while (ch != EOF && isspace(ch));

        while (ch != EOF && !isspace(ch))
        {
            s += char(ch);
            ch = get();
        }
        return !s.empty();
    }

    // 整数路径直接从缓冲区解析，不创建字符串；检查范围和 EOF。
    template <class T> bool integer(T& out)
    {
        int ch;
        do
        {
            ch = get();
        } while (ch != EOF && isspace(ch));

        if (ch == EOF)
            return false;

        bool neg = ch == '-';
        if (neg || ch == '+')
            ch = get();

        const bool signedType = numeric_limits<T>::is_signed;
        const u128 positive = u128(numeric_limits<T>::max());
        const u128 limit = neg && signedType ? positive + 1 : positive;
        u128 value = 0;
        bool valid = ch >= '0' && ch <= '9' && (!neg || signedType);

        while (ch != EOF && !isspace(ch))
        {
            if (ch < '0' || ch > '9')
                valid = false;
            else if (valid)
            {
                unsigned d = unsigned(ch - '0');
                if (d > limit || value > (limit - d) / 10)
                    valid = false;
                else
                    value = value * 10 + d;
            }
            ch = get();
        }

        if (!valid)
            return false;
        if (neg && value == positive + 1)
            out = numeric_limits<T>::min();
        else if (neg)
            out = T(-i128(value));
        else
            out = T(value);
        return true;
    }
};

Reader reader;

template <class T> typename enable_if<detail::IsInt<T>::value &&
    !is_same<T, char>::value && !is_same<T, bool>::value, bool>::type fast(T& x)
{
    return reader.integer(x);
}

inline bool fast(string& x)
{
    return reader.token(x);
}

inline bool fast(char& x)
{
    return reader.character(x);
}

template <class T> typename enable_if<!detail::IsInt<T>::value ||
    is_same<T, bool>::value, bool>::type fast(T& x)
{
    string s;
    if (!reader.token(s))
        return false;
    istringstream in(s);
    return bool(in >> x) && in.peek() == EOF;
}

template <class T> bool standard(T& x)
{
    return bool(cin >> x);
}

// 128 位整数没有标准流提取运算符；普通模式用 token 解析。
template <class T> bool wide(T& x)
{
    string s;
    if (!(cin >> s))
        return false;

    bool neg = s[0] == '-';
    size_t k = (neg || s[0] == '+') ? 1 : 0;
    const bool signedType = numeric_limits<T>::is_signed;
    u128 max = u128(numeric_limits<T>::max());
    u128 limit = neg && signedType ? max + 1 : max;
    u128 value = 0;

    if (k == s.size() || (neg && !signedType))
        return false;

    for (; k < s.size(); ++k)
    {
        if (s[k] < '0' || s[k] > '9')
            return false;
        unsigned d = unsigned(s[k] - '0');
        if (value > (limit - d) / 10)
            return false;
        value = value * 10 + d;
    }

    if (neg && value == max + 1)
        x = numeric_limits<T>::min();
    else if (neg)
        x = T(-i128(value));
    else
        x = T(value);
    return true;
}

inline bool standard(i128& x)
{
    return wide(x);
}

inline bool standard(u128& x)
{
    return wide(x);
}

template <class T> bool read(T& x)
{
#if NINA_INPUT
    return fast(x);
#else
    return standard(x);
#endif
}

template <class T> T read()
{
    T x{};
    if (!read(x))
        throw runtime_error("Nina input: EOF, invalid token or out of range");
    return x;
}

template <class T> vector<T> vec(size_t n)
{
    vector<T> v;
    v.reserve(n);
    for (size_t i = 0; i < n; ++i)
        v.push_back(read<T>());
    return v;
}
} // namespace input

} // namespace nt

// ==================== STL OPS / 容器运算符实现 ====================
// 普通 cout 支持数学实验中的容器输出（可关闭）。
#if NINA_STL_OPS
inline ostream& operator<<(ostream& out, i128 x)
{
    return out << nt::str(x);
}

inline ostream& operator<<(ostream& out, u128 x)
{
    return out << nt::detail::uintText(x);
}

#define NINA_PRINT_STL(Container) \
    template <class... T> ostream& operator<<(ostream& out, const Container<T...>& x) \
    { \
        nt::detail::Printer{out}.put(x); \
        return out; \
    }

NINA_PRINT_STL(vector)
NINA_PRINT_STL(deque)
NINA_PRINT_STL(set)
NINA_PRINT_STL(multiset)
NINA_PRINT_STL(unordered_set)
NINA_PRINT_STL(unordered_multiset)
NINA_PRINT_STL(map)
NINA_PRINT_STL(multimap)
NINA_PRINT_STL(unordered_map)
NINA_PRINT_STL(unordered_multimap)
NINA_PRINT_STL(pair)
NINA_PRINT_STL(tuple)
NINA_PRINT_STL(stack)
NINA_PRINT_STL(queue)
NINA_PRINT_STL(priority_queue)
#undef NINA_PRINT_STL

template <class T, size_t N> ostream& operator<<(ostream& out, const array<T, N>& x)
{
    nt::detail::Printer{out}.put(x);
    return out;
}

// 容器追加：a += x，兼容自定义分配器/比较器。
#define NINA_APPEND(Container, Method) \
    template <class T, class... A> Container<T, A...>& \
    operator+=(Container<T, A...>& c, const typename Container<T, A...>::value_type& x) \
    { \
        c.Method(x); \
        return c; \
    }

NINA_APPEND(vector, push_back)
NINA_APPEND(deque, push_back)
NINA_APPEND(stack, push)
NINA_APPEND(queue, push)
NINA_APPEND(priority_queue, push)
NINA_APPEND(set, insert)
NINA_APPEND(multiset, insert)
NINA_APPEND(unordered_set, insert)
NINA_APPEND(unordered_multiset, insert)
#undef NINA_APPEND

// 数学集合操作：同一比较规则的 std::set；不适用于 multiset。
template <class T, class C, class A> set<T, C, A> operator|(const set<T, C, A>& a,
                                                           const set<T, C, A>& b)
{
    set<T, C, A> r(a.key_comp(), a.get_allocator());
    set_union(a.begin(), a.end(), b.begin(), b.end(), inserter(r, r.end()), a.key_comp());
    return r;
}

template <class T, class C, class A> set<T, C, A> operator&(const set<T, C, A>& a,
                                                           const set<T, C, A>& b)
{
    set<T, C, A> r(a.key_comp(), a.get_allocator());
    set_intersection(a.begin(), a.end(), b.begin(), b.end(), inserter(r, r.end()), a.key_comp());
    return r;
}

template <class T, class C, class A> set<T, C, A> operator-(const set<T, C, A>& a,
                                                           const set<T, C, A>& b)
{
    set<T, C, A> r(a.key_comp(), a.get_allocator());
    set_difference(a.begin(), a.end(), b.begin(), b.end(), inserter(r, r.end()), a.key_comp());
    return r;
}

template <class T, class C, class A> set<T, C, A> operator^(const set<T, C, A>& a,
                                                           const set<T, C, A>& b)
{
    set<T, C, A> r(a.key_comp(), a.get_allocator());
    set_symmetric_difference(a.begin(), a.end(), b.begin(), b.end(), inserter(r, r.end()),
                             a.key_comp());
    return r;
}

template <class T, class C, class A> set<T, C, A>& operator-=(set<T, C, A>& a, const T& x)
{
    a.erase(x);
    return a;
}
#endif // NINA_STL_OPS

// ==================== FORMAT14 / C++20 format 的轻量替代 ====================
namespace nt
{
namespace fmt14
{
struct Spec
{
    char fill = ' ', align = 0, sign = 0, type = 0;
    bool alt = false, zero = false;
    size_t width = 0;
    int precision = -1;
};

inline size_t number(const string& s, size_t& i)
{
    size_t n = 0;
    size_t start = i;
    while (i < s.size() && isdigit(static_cast<unsigned char>(s[i])))
    {
        n = n * 10 + unsigned(s[i++] - '0');
        if (n > 1000000)
            throw invalid_argument("format: field too large");
    }
    if (i == start)
        throw invalid_argument("format: expected number");
    return n;
}

inline bool isAlign(char c)
{
    return c == '<' || c == '>' || c == '^';
}

inline Spec parse(const string& s)
{
    Spec f;
    size_t i = 0;

    if (s.size() >= 2 && isAlign(s[1]))
    {
        f.fill = s[0];
        f.align = s[1];
        i = 2;
    }
    else if (!s.empty() && isAlign(s[0]))
        f.align = s[i++];

    if (i < s.size() && (s[i] == '+' || s[i] == '-' || s[i] == ' '))
        f.sign = s[i++];
    if (i < s.size() && s[i] == '#')
    {
        f.alt = true;
        ++i;
    }
    if (i < s.size() && s[i] == '0')
    {
        f.zero = true;
        ++i;
    }
    if (i < s.size() && isdigit(static_cast<unsigned char>(s[i])))
        f.width = number(s, i);
    if (i < s.size() && s[i] == '.')
    {
        ++i;
        f.precision = int(number(s, i));
        if (f.precision > 10000)
            throw invalid_argument("format: precision too large");
    }
    if (i < s.size())
        f.type = s[i++];
    if (i != s.size())
        throw invalid_argument("format: unsupported specification");
    return f;
}

inline string pad(string s, const Spec& f, bool numeric = false, size_t prefix = 0)
{
    if (s.size() >= f.width)
        return s;
    size_t n = f.width - s.size();
    if (numeric && f.zero && !f.align)
    {
        s.insert(prefix, n, '0');
        return s;
    }
    char align = f.align ? f.align : (numeric ? '>' : '<');
    if (align == '<')
        return s + string(n, f.fill);
    if (align == '^')
        return string(n / 2, f.fill) + s + string(n - n / 2, f.fill);
    return string(n, f.fill) + s;
}

inline string text(string s, const Spec& f)
{
    if ((f.type && f.type != 's') || f.sign || f.zero || f.alt)
        throw invalid_argument("format: invalid text specification");
    if (f.precision >= 0 && size_t(f.precision) < s.size())
        s.resize(size_t(f.precision));
    return pad(s, f);
}

inline string signPrefix(bool neg, char sign)
{
    if (neg)
        return "-";
    if (sign == '+' || sign == ' ')
        return string(1, sign);
    return "";
}

template <class T> typename enable_if<detail::IsInt<T>::value, string>::type
arg(const T& x, const Spec& f)
{
    if (!f.type && is_same<T, char>::value)
        return text(string(1, char(x)), f);
    if ((!f.type || f.type == 's') && is_same<T, bool>::value)
        return text(x ? "true" : "false", f);
    if (f.type == 'c')
    {
        if (u128(x) > 255)
            throw invalid_argument("format: character out of range");
        Spec t = f;
        t.type = 's';
        if (t.precision >= 0)
            throw invalid_argument("format: character precision");
        return text(string(1, char(x)), t);
    }
    if (f.precision >= 0)
        throw invalid_argument("format: integer precision not supported");

    unsigned base = 10;
    bool upper = f.type == 'X' || f.type == 'B';
    switch (f.type)
    {
    case 0: case 'd': break;
    case 'b': case 'B': base = 2; break;
    case 'o': base = 8; break;
    case 'x': case 'X': base = 16; break;
    default: throw invalid_argument("format: unsupported integer type");
    }
    // 避免最小有符号整数取负导致溢出。
    bool neg = numeric_limits<T>::is_signed && x < T(0);
    u128 u = neg ? u128(0) - u128(x) : u128(x);
    string p = signPrefix(neg, f.sign);
    if (f.alt)
    {
        if (base == 2)
            p += upper ? "0B" : "0b";
        else if (base == 16)
            p += upper ? "0X" : "0x";
        else if (base == 8 && u)
            p += '0';
    }
    return pad(p + detail::uintText(u, base, upper), f, true, p.size());
}

template <class T> typename enable_if<is_floating_point<T>::value, string>::type
arg(const T& x, const Spec& f)
{
    ostringstream s;
    s.imbue(locale::classic());
    switch (f.type)
    {
    case 0: case 'g': case 'G': s << defaultfloat; break;
    case 'f': case 'F': s << fixed; break;
    case 'e': case 'E': s << scientific; break;
    default: throw invalid_argument("format: unsupported floating type");
    }
    if (f.type == 'E' || f.type == 'F' || f.type == 'G')
        s << uppercase;
    if (f.alt)
        s << showpoint;
    if (f.precision >= 0)
        s << setprecision(f.precision);
    else if (!f.type)
        s << setprecision(numeric_limits<T>::digits10 + 1);
    else
        s << setprecision(6);
    bool neg = signbit(x);
    string p = signPrefix(neg, f.sign);
    s << (neg ? -x : x);
    Spec t = f;
    if (!isfinite(x))
        t.zero = false;
    return pad(p + s.str(), t, true, p.size());
}

template <class T> typename enable_if<!detail::IsInt<T>::value &&
    !is_floating_point<T>::value, string>::type arg(const T& x, const Spec& f)
{
    return text(nt::repr(x), f);
}
} // namespace fmt14

// 支持 {} / {0} / {:08d} / {:.2f} / {{ }} 等；运行时检查格式。
template <class... T> string format(const string& pattern, const T&... x)
{
    using Arg = function<string(const fmt14::Spec&)>;
    vector<Arg> args = {Arg([&x](const fmt14::Spec& f)
    {
        return fmt14::arg(x, f);
    })...};
    string out;
    size_t next = 0;
    int mode = 0; // 1 自动编号，2 手动编号；禁止混用。

    for (size_t i = 0; i < pattern.size(); ++i)
    {
        char c = pattern[i];
        if (c != '{' && c != '}')
        {
            out += c;
            continue;
        }
        if (i + 1 < pattern.size() && pattern[i + 1] == c)
        {
            out += c;
            ++i;
            continue;
        }
        if (c == '}')
            throw invalid_argument("format: unmatched }");
        size_t end = pattern.find('}', i + 1);
        if (end == string::npos)
            throw invalid_argument("format: unmatched {");
        string field = pattern.substr(i + 1, end - i - 1);
        size_t pos = 0, id;
        if (field.empty() || field[0] == ':')
        {
            if (mode == 2)
                throw invalid_argument("format: mixed field numbering");
            mode = 1;
            id = next++;
        }
        else
        {
            if (mode == 1)
                throw invalid_argument("format: mixed field numbering");
            mode = 2;
            id = fmt14::number(field, pos);
        }
        if (id >= args.size())
            throw invalid_argument("format: argument index out of range");
        if (pos < field.size() && field[pos++] != ':')
            throw invalid_argument("format: invalid field");
        out += args[id](fmt14::parse(field.substr(pos)));
        i = end;
    }
    return out;
}

template <class... T> void print(const string& pattern, const T&... x)
{
    cout << nt::format(pattern, x...);
}

template <class... T> void println(const string& pattern, const T&... x)
{
    cout << nt::format(pattern, x...) << '\n';
}
} // namespace nt


// ==================== LIBRARY / 底层实现（通常不需要修改） ====================
namespace nt
{
string str(i128 x)
{
    bool neg = x < 0;
    u128 u = neg ? u128(0) - u128(x) : u128(x);
    string s;
    do
    {
        s += char('0' + u % 10);
        u /= 10;
    } while (u);
    if (neg)
        s += '-';
    reverse(s.begin(), s.end());
    return s;
}

ll narrow(i128 x)
{
    if (x < numeric_limits<ll>::min() || x > numeric_limits<ll>::max())
        throw overflow_error("int64 overflow");
    return ll(x);
}

ll add(ll a, ll b)
{
    return narrow(i128(a) + b);
}

ll mul(ll a, ll b)
{
    return narrow(i128(a) * b);
}

ll gcd(ll a, ll b)
{
    i128 x = a, y = b;
    if (x < 0)
        x = -x;
    if (y < 0)
        y = -y;
    while (y)
    {
        i128 t = x % y;
        x = y;
        y = t;
    }
    return narrow(x);
}

ll lcm(ll a, ll b)
{
    if (!a || !b)
        return 0;
    i128 t = i128(a / gcd(a, b)) * b;
    return narrow(t < 0 ? -t : t);
}

ll mod(ll a, ll m)
{
    if (m <= 0)
        throw invalid_argument("modulus");
    ll r = a % m;
    return r < 0 ? r + m : r;
}

ll qpow(ll a, ull n)
{
    ll r = 1;
    while (n)
    {
        if (n & 1)
            r = mul(r, a);
        n >>= 1;
        if (n)
            a = mul(a, a);
    }
    return r;
}

ll powmod(ll a, ull n, ll m)
{
    a = mod(a, m);
    ll r = 1 % m;
    while (n)
    {
        if (n & 1)
            r = ll(i128(r) * a % m);
        a = ll(i128(a) * a % m);
        n >>= 1;
    }
    return r;
}

ll isqrt(ll n)
{
    if (n < 0)
        throw invalid_argument("sqrt negative");
    ll r = ll(sqrtl(n));
    while (i128(r + 1) * (r + 1) <= n)
        ++r;
    while (i128(r) * r > n)
        --r;
    return r;
}

bool square(ll n)
{
    return n >= 0 && i128(isqrt(n)) * isqrt(n) == n;
}

bool prime(ll n)
{
    if (n < 2)
        return false;
    if (n % 2 == 0)
        return n == 2;
    for (ll i = 3; i <= n / i; i += 2)
        if (n % i == 0)
            return false;
    return true;
}

vl primes(int n)
{
    if (n < 2)
        return {};
    vector<bool> s(size_t(n) + 1, true);
    vl v;
    for (ll i = 2; i <= n; ++i)
        if (s[i])
        {
            v.push_back(i);
            if (i <= n / i)
                for (ll j = i * i; j <= n; j += i)
                    s[j] = false;
        }
    return v;
}

vector<pair<ll, int>> factor(ll n)
{
    if (n < 1)
        throw invalid_argument("factor positive");
    vector<pair<ll, int>> v;
    for (ll i = 2; i <= n / i; ++i)
        if (n % i == 0)
        {
            int k = 0;
            do
            {
                n /= i;
                ++k;
            } while (n % i == 0);
            v.emplace_back(i, k);
        }
    if (n > 1)
        v.emplace_back(n, 1);
    return v;
}

vl divisors(ll n)
{
    if (n < 1)
        throw invalid_argument("divisors positive");
    vl v;
    for (ll i = 1; i <= n / i; ++i)
        if (n % i == 0)
        {
            v.push_back(i);
            if (i != n / i)
                v.push_back(n / i);
        }
    sort(v.begin(), v.end());
    return v;
}

ll floordiv(ll a, ll b)
{
    if (!b)
        throw domain_error("divide by zero");
    i128 x = a, y = b, q = x / y, r = x % y;
    if (r && ((r < 0) != (y < 0)))
        --q;
    return narrow(q);
}

ll ceildiv(ll a, ll b)
{
    if (!b)
        throw domain_error("divide by zero");
    i128 x = a, y = b, q = x / y, r = x % y;
    if (r && ((r < 0) == (y < 0)))
        ++q;
    return narrow(q);
}

ll invmod(ll a, ll m)
{
    if (m <= 1)
        throw invalid_argument("modulus");
    i128 x = mod(a, m), y = m, u = 1, v = 0;
    while (y)
    {
        i128 q = x / y, t = x % y;
        x = y;
        y = t;
        t = u - q * v;
        u = v;
        v = t;
    }
    if (x != 1)
        throw domain_error("no inverse");
    return mod(ll(u % m), m);
}

ull C(ll n, ll r)
{
    if (n < 0 || r < 0 || r > n)
        return 0;
    r = min(r, n - r);
    ull v = 1;
    for (ll k = 1; k <= r; ++k)
    {
        u128 x = u128(v) * ull(n - r + k) / ull(k);
        if (x > numeric_limits<ull>::max())
            throw overflow_error("C");
        v = ull(x);
    }
    return v;
}

ull P(ll n, ll r)
{
    if (n < 0 || r < 0 || r > n)
        return 0;
    ull v = 1;
    for (ll i = 0; i < r; ++i)
    {
        u128 x = u128(v) * ull(n - i);
        if (x > numeric_limits<ull>::max())
            throw overflow_error("P");
        v = ull(x);
    }
    return v;
}

ull fac(ll n)
{
    if (n < 0)
        throw invalid_argument("factorial");
    return P(n, n);
}

vector<vector<ull>> pascal(int n)
{
    if (n < 0 || n > 67)
        throw invalid_argument("Pascal uint64: n<=67");
    vector<vector<ull>> a(n + 1);
    for (int i = 0; i <= n; ++i)
    {
        a[i].assign(i + 1, 1);
        for (int j = 1; j < i; ++j)
            a[i][j] = a[i - 1][j - 1] + a[i - 1][j];
    }
    return a;
}

ll Cmod(int n, int r, ll m)
{
    if (m <= 0)
        throw invalid_argument("modulus");
    if (n < 0 || r < 0 || r > n)
        return 0;
    r = min(r, n - r);
    vl a(r + 1);
    a[0] = 1 % m;
    for (ll i = 1; i <= n; ++i)
        for (ll j = min<ll>(i, r); j > 0; --j)
            a[j] = ll((i128(a[j]) + a[j - 1]) % m);
    return a[r];
}

ll sumAP(ll a, ll d, ll n)
{
    if (n < 0)
        throw invalid_argument("n");
    if (!n)
        return 0; // 防止 128 位中间乘积溢出：先约分，再判断 64 位结果。
    i128 x = n, y = 2 * i128(a) + i128(n - 1) * d;
    if (x % 2 == 0)
        x /= 2;
    else
        y /= 2;
    if (y > numeric_limits<ll>::max() || y < numeric_limits<ll>::min())
        throw overflow_error("sumAP");
    return narrow(x * y);
}

ld sumGP(ld a, ld q, ll n)
{
    if (n < 0)
        throw invalid_argument("n");
    if (!n)
        return 0;
    if (q == 1)
        return a * n;
    return a * (1 - powl(q, n)) / (1 - q);
}

ld rad(ld a)
{
    return a * PI / 180;
}

ld deg(ld a)
{
    return a * 180 / PI;
}

ld sind(ld a)
{
    return sinl(rad(a));
}

ld cosd(ld a)
{
    return cosl(rad(a));
}

ld tand(ld a)
{
    return tanl(rad(a));
}

bool eq(ld a, ld b, ld eps)
{
    return a == b ||
           (isfinite(a) && isfinite(b) && fabsl(a - b) <= eps * max({1.L, fabsl(a), fabsl(b)}));
}

ld hypot2(ld a, ld b)
{
    return hypotl(a, b);
}

ld coslaw(ld a, ld b, ld t)
{
    if (a < 0 || b < 0)
        throw invalid_argument("side");
    return hypotl(a - b, 2 * sqrtl(a) * sqrtl(b) * sinl(t / 2));
}

ld heron(ld a, ld b, ld c)
{
    if (a <= 0 || b <= 0 || c <= 0 || a + b <= c || a + c <= b || b + c <= a)
        throw domain_error("triangle");
    ld s = (a + b + c) / 2;
    return sqrtl(s * (s - a) * (s - b) * (s - c));
}

Roots quad(ld a, ld b, ld c)
{
    if (a == 0)
    {
        if (b == 0)
            return {c == 0 ? -1 : 0, {}};
        return {1, {-c / b}};
    }
    ld d = b * b - 4 * a * c;
    if (d < 0)
        return {};
    if (d == 0)
        return {1, {-b / (2 * a)}};
    ld q = -0.5L * (b + copysignl(sqrtl(d), b));
    ld x = q / a, y = c / q;
    if (x > y)
        swap(x, y);
    return {2, {x, y}};
}

pair<ld, ld> linear2(ld a, ld b, ld c, ld d, ld e, ld f)
{
    ld z = a * e - b * d;
    if (z == 0)
        throw domain_error("no unique solution");
    return {(c * e - b * f) / z, (a * f - c * d) / z};
}

Pt Pt::operator+(Pt b) const
{
    return {x + b.x, y + b.y};
}

Pt Pt::operator-(Pt b) const
{
    return {x - b.x, y - b.y};
}

Pt Pt::operator*(ld k) const
{
    return {x * k, y * k};
}

ld dot(Pt a, Pt b)
{
    return a.x * b.x + a.y * b.y;
}

ld cross(Pt a, Pt b)
{
    return a.x * b.y - a.y * b.x;
}

ld norm(Pt a)
{
    return hypotl(a.x, a.y);
}

ld dist(Pt a, Pt b)
{
    return norm(a - b);
}

ld angle(Pt a, Pt b)
{
    if (norm(a) == 0 || norm(b) == 0)
        throw domain_error("zero vector");
    return atan2l(fabsl(cross(a, b)), dot(a, b));
}

ld area(const vector<Pt>& p)
{
    ld s = 0;
    for (size_t i = 0; i < p.size(); ++i)
        s += cross(p[i], p[(i + 1) % p.size()]);
    return fabsl(s) / 2;
}

static i128 ab(i128 x)
{
    return x < 0 ? -x : x;
}

ll manhattan(ll x, ll y, ll a, ll b)
{
    return narrow(ab(i128(x) - a) + ab(i128(y) - b));
}

ll chebyshev(ll x, ll y, ll a, ll b)
{
    return narrow(max(ab(i128(x) - a), ab(i128(y) - b)));
}

bool in(ll x, ll l, ll r)
{
    return l <= x && x <= r;
}

bool inside(ll x, ll y, ll n, ll m, ll b)
{
    return i128(x) - b >= 0 && i128(x) - b < n && i128(y) - b >= 0 && i128(y) - b < m;
}

static Rat rat128(i128 a, i128 b)
{
    if (!b)
        throw domain_error("zero denominator");
    if (b < 0)
    {
        a = -a;
        b = -b;
    }
    i128 x = ab(a), y = b;
    while (y)
    {
        i128 t = x % y;
        x = y;
        y = t;
    }
    Rat r;
    r.p = narrow(a / x);
    r.q = narrow(b / x);
    return r;
}

Rat::Rat(ll a, ll b) : p(0), q(1)
{
    if (a == 0 && b == 1)
        return;
    *this = rat128(a, b);
}

Rat Rat::operator+(Rat b) const
{
    return rat128(i128(p) * b.q + i128(b.p) * q, i128(q) * b.q);
}

Rat Rat::operator-(Rat b) const
{
    return rat128(i128(p) * b.q - i128(b.p) * q, i128(q) * b.q);
}

Rat Rat::operator*(Rat b) const
{
    return rat128(i128(p) * b.p, i128(q) * b.q);
}

Rat Rat::operator/(Rat b) const
{
    return rat128(i128(p) * b.q, i128(q) * b.p);
}

bool Rat::operator==(Rat b) const
{
    return p == b.p && q == b.q;
}

bool Rat::operator<(Rat b) const
{
    return i128(p) * b.q < i128(b.p) * q;
}

ld Rat::val() const
{
    return ld(p) / q;
}

ostream& operator<<(ostream& o, Rat a)
{
    return o << a.p << '/' << a.q;
}

template <class T> T Seq<T>::operator()(ll n) const
{
    if (n < base)
        throw out_of_range("sequence index");
    return f(n);
}

template <class T> vector<T> Seq<T>::table(ll first, size_t count) const
{
    if (first < base)
        throw out_of_range("sequence index");
    vector<T> v;
    v.reserve(count);
    for (size_t i = 0; i < count; ++i)
        v.push_back((*this)(narrow(i128(first) + i)));
    return v;
}

template <class T> bool Seq<T>::contains(T v, ll l, ll r) const
{
    if (l < base)
        throw out_of_range("sequence index");
    for (i128 i = l; i <= r; ++i)
        if ((*this)(ll(i)) == v)
            return true;
    return false;
}

template <class T> pair<bool, ll> Seq<T>::find(T v, ll l, ll r) const
{
    if (l < base)
        throw out_of_range("sequence index");
    for (i128 i = l; i <= r; ++i)
        if ((*this)(ll(i)) == v)
            return {true, ll(i)};
    return {false, 0};
}

template <class T> pair<bool, ll> Seq<T>::findMono(T v, ll l, ll r, bool increasing) const
{
    if (l < base)
        throw out_of_range("sequence index");
    i128 lo = l, hi = r;
    while (lo < hi)
    {
        i128 m = lo + (hi - lo) / 2;
        T x = (*this)(ll(m));
        if (increasing ? x < v : x > v)
            lo = m + 1;
        else
            hi = m;
    }
    if (lo <= r && (*this)(ll(lo)) == v)
        return {true, ll(lo)};
    return {false, 0};
}

template <class F> auto seq(F f, ll base) -> Seq<typename decay<decltype(f(ll{}))>::type>
{
    return {f, base};
}

Seq<ll> AP(ll a, ll d, ll b)
{
    return seq(
        [=](ll n)
        {
            i128 k = i128(n) - b; // 检查结果范围后再乘，避免极端下标溢出
            if (d > 0 && k > (i128(numeric_limits<ll>::max()) - a) / d)
                throw overflow_error("AP");
            if (d < 0 && k > (i128(a) - numeric_limits<ll>::min()) / -i128(d))
                throw overflow_error("AP");
            return narrow(i128(a) + k * d);
        },
        b);
}

Seq<ld> GP(ld a, ld q, ll b)
{
    return seq(
        [=](ll n)
        {
            u128 k = u128(i128(n) - b);
            ld v = 1, t = q;
            while (k)
            {
                if (k & 1)
                    v *= t;
                k >>= 1;
                if (k)
                    t *= t;
            }
            return a * v;
        },
        b);
}

bool inAP(ll v, ll a, ll d)
{
    i128 x = i128(v) - a;
    return d == 0 ? x == 0 : x % d == 0 && x / d >= 0;
}

Fit fitAP(const vector<ld>& v, ll b)
{
    if (v.size() < 2)
        return {};
    ld d = v[1] - v[0];
    for (size_t i = 1; i < v.size(); ++i)
        if (!eq(v[i], v[0] + i * d))
            return {};
    return {true, v[0], d, b};
}

Fit fitGP(const vector<ld>& v, ll b)
{
    if (v.size() < 2 || v[0] == 0)
        return {};
    ld q = v[1] / v[0];
    for (size_t i = 1; i < v.size(); ++i)
        if (!eq(v[i], v[i - 1] * q))
            return {};
    return {true, v[0], q, b, true};
}

vector<vl> diffs(vl v)
{
    vector<vl> a;
    while (!v.empty())
    {
        a.push_back(v);
        for (size_t i = 1; i < v.size(); ++i)
            v[i - 1] = narrow(i128(v[i]) - v[i - 1]);
        v.pop_back();
    }
    return a;
}

ld interp(const vector<ld>& a, ld n, ll b)
{
    if (a.empty())
        throw invalid_argument("empty data");
    auto v = a;
    ld t = n - b, c = 1, s = v[0];
    for (size_t k = 1; k < a.size(); ++k)
    {
        for (size_t i = 0; i < a.size() - k; ++i)
            v[i] = v[i + 1] - v[i];
        c *= (t - (k - 1)) / k;
        s += c * v[0];
    }
    return s;
}

Poly::Poly(initializer_list<ld> v) : Poly(vector<ld>(v))
{
}

Poly::Poly(vector<ld> v) : c(move(v))
{
    while (c.size() > 1 && c.back() == 0)
        c.pop_back();
    if (c.empty())
        c.push_back(0);
}

ld Poly::operator()(ld x) const
{
    ld y = 0;
    for (auto it = c.rbegin(); it != c.rend(); ++it)
        y = y * x + *it;
    return y;
}

Poly Poly::derivative() const
{
    vector<ld> v;
    for (size_t i = 1; i < c.size(); ++i)
        v.push_back(c[i] * i);
    return Poly(v);
}

Poly Poly::antiderivative(ld k) const
{
    vector<ld> v{k};
    for (size_t i = 0; i < c.size(); ++i)
        v.push_back(c[i] / (i + 1));
    return Poly(v);
}

ld Poly::integrate(ld a, ld b) const
{
    auto f = antiderivative();
    return f(b) - f(a);
}

string Poly::text() const
{
    ostringstream s;
    s << setprecision(12);
    bool first = true;
    for (size_t i = c.size(); i-- > 0;)
    {
        ld v = c[i];
        if (v == 0)
            continue;
        if (first)
        {
            if (v < 0)
                s << '-';
        }
        else
            s << (v < 0 ? " - " : " + ");
        v = fabsl(v);
        if (!i || v != 1)
        {
            s << v;
            if (i)
                s << '*';
        }
        if (i)
        {
            s << 'x';
            if (i > 1)
                s << '^' << i;
        }
        first = false;
    }
    return first ? "0" : s.str();
}

Poly operator+(Poly a, Poly b)
{
    a.c.resize(max(a.c.size(), b.c.size()));
    for (size_t i = 0; i < b.c.size(); ++i)
        a.c[i] += b.c[i];
    return Poly(a.c);
}

Poly operator-(Poly a, Poly b)
{
    for (auto& x : b.c)
        x = -x;
    return a + b;
}

Poly operator*(Poly a, Poly b)
{
    vector<ld> v(a.c.size() + b.c.size() - 1);
    for (size_t i = 0; i < a.c.size(); ++i)
        for (size_t j = 0; j < b.c.size(); ++j)
            v[i + j] += a.c[i] * b.c[j];
    return Poly(v);
}
// 单变量表达式树。^ 在 C++ 中是异或；请使用 nt::pow(x,n)。
enum class Op
{
    K,
    X,
    A,
    S,
    M,
    Q,
    P,
    Sin,
    Cos,
    Exp,
    Log,
    Pow
};

struct Node
{
    Op op;
    ld k;
    ll n;
    shared_ptr<const Node> a, b;

    Node(Op o, ld k = 0, ll n = 0, shared_ptr<const Node> a = {}, shared_ptr<const Node> b = {})
        : op(o), k(k), n(n), a(move(a)), b(move(b))
    {
    }
};

Expr::Expr(ld v) : p(make_shared<Node>(Op::K, v))
{
}

Expr::Expr(shared_ptr<const Node> x) : p(move(x))
{
}

static Expr node(Op o, Expr a, Expr b = 0, ll n = 0)
{
    return Expr(make_shared<Node>(o, 0, n, a.p, b.p));
}

Expr var()
{
    return Expr(make_shared<Node>(Op::X));
}

Expr operator+(Expr a, Expr b)
{
    return node(Op::A, a, b);
}

Expr operator-(Expr a, Expr b)
{
    return node(Op::S, a, b);
}

Expr operator-(Expr a)
{
    return Expr(0.L) - a;
}

Expr operator*(Expr a, Expr b)
{
    return node(Op::M, a, b);
}

Expr operator/(Expr a, Expr b)
{
    return node(Op::Q, a, b);
}

Expr pow(Expr a, ll n)
{
    return node(Op::P, a, 0, n);
}

Expr pow(Expr a, Expr b)
{
    return node(Op::Pow, a, b);
}

Expr square(Expr a)
{
    return nt::pow(a, 2);
}

Expr sin(Expr a)
{
    return node(Op::Sin, a);
}

Expr cos(Expr a)
{
    return node(Op::Cos, a);
}

Expr exp(Expr a)
{
    return node(Op::Exp, a);
}

Expr log(Expr a)
{
    return node(Op::Log, a);
}

static ld ipow(ld a, ll n)
{
    bool neg = n < 0;
    ull k = neg ? ull(0) - ull(n) : ull(n);
    ld v = 1;
    while (k)
    {
        if (k & 1)
            v *= a;
        k >>= 1;
        if (k)
            a *= a;
    }
    return neg ? 1 / v : v;
}

ld Expr::operator()(ld x) const
{
    if (p->op == Op::K)
        return p->k;
    if (p->op == Op::X)
        return x;
    Expr a(p->a), b(p->b);
    ld v = a(x);
    switch (p->op)
    {
    case Op::A:
        return v + b(x);
    case Op::S:
        return v - b(x);
    case Op::M:
        return v * b(x);
    case Op::Q:
        return v / b(x);
    case Op::P:
        return ipow(v, p->n);
    case Op::Pow:
        return powl(v, b(x));
    case Op::Sin:
        return sinl(v);
    case Op::Cos:
        return cosl(v);
    case Op::Exp:
        return expl(v);
    case Op::Log:
        return logl(v);
    default:
        throw logic_error("expression");
    }
}

Expr Expr::derivative() const
{
    if (p->op == Op::K)
        return 0.L;
    if (p->op == Op::X)
        return 1.L;
    Expr a(p->a), b(p->b), d = a.derivative();
    switch (p->op)
    {
    case Op::A:
        return d + b.derivative();
    case Op::S:
        return d - b.derivative();
    case Op::M:
        return d * b + a * b.derivative();
    case Op::Q:
        return (d * b - a * b.derivative()) / nt::pow(b, 2);
    case Op::P:
        if (!p->n)
            return 0.L;
        if (p->n == numeric_limits<ll>::min())
            throw overflow_error("exponent");
        return ld(p->n) * nt::pow(a, p->n - 1) * d;
    case Op::Pow:
        return nt::pow(a, b) * (b.derivative() * nt::log(a) + b * d / a);
    case Op::Sin:
        return nt::cos(a) * d;
    case Op::Cos:
        return -nt::sin(a) * d;
    case Op::Exp:
        return nt::exp(a) * d;
    case Op::Log:
        return d / a;
    default:
        throw logic_error("expression");
    }
}

static string num(ld x)
{
    ostringstream s;
    s << setprecision(12) << x;
    return s.str();
}

string Expr::text() const
{
    if (p->op == Op::K)
        return num(p->k);
    if (p->op == Op::X)
        return "x";
    Expr a(p->a), b(p->b);
    string s = a.text();
    switch (p->op)
    {
    case Op::A:
        return "(" + s + "+" + b.text() + ")";
    case Op::S:
        return "(" + s + "-" + b.text() + ")";
    case Op::M:
        return "(" + s + "*" + b.text() + ")";
    case Op::Q:
        return "(" + s + "/" + b.text() + ")";
    case Op::P:
        return "(" + s + "^" + to_string(p->n) + ")";
    case Op::Pow:
        return "(" + s + "^(" + b.text() + "))";
    case Op::Sin:
        return "sin(" + s + ")";
    case Op::Cos:
        return "cos(" + s + ")";
    case Op::Exp:
        return "exp(" + s + ")";
    case Op::Log:
        return "log(" + s + ")";
    default:
        throw logic_error("expression");
    }
}

ostream& operator<<(ostream& o, const Expr& f)
{
    return o << f.text();
}

static Poly aspoly(Expr e)
{
    auto p = e.p;
    if (p->op == Op::K)
        return {p->k};
    if (p->op == Op::X)
        return {0, 1};
    Expr a(p->a), b(p->b);
    switch (p->op)
    {
    case Op::A:
        return aspoly(a) + aspoly(b);
    case Op::S:
        return aspoly(a) - aspoly(b);
    case Op::M:
        return aspoly(a) * aspoly(b);
    case Op::Q:
    {
        auto d = aspoly(b);
        if (d.c.size() != 1 || d.c[0] == 0)
            break;
        auto r = aspoly(a);
        for (auto& v : r.c)
            v /= d.c[0];
        return Poly(r.c);
    }
    case Op::P:
    {
        if (p->n < 0 || p->n > 1000)
            break;
        Poly r{1}, v = aspoly(a);
        for (ll i = 0; i < p->n; ++i)
            r = r * v;
        return r;
    }
    default:
        break;
    }
    throw domain_error("not a supported polynomial");
}

static Expr frompoly(const Poly& f)
{
    Expr x = var(), s = 0.L;
    for (auto i = f.c.rbegin(); i != f.c.rend(); ++i)
        s = s * x + *i;
    return s;
}

Expr Expr::antiderivative() const
{
    try
    {
        return frompoly(aspoly(*this).antiderivative());
    }
    catch (const domain_error&)
    {
    }
    Expr a(p->a), b(p->b);
    switch (p->op)
    {
    case Op::A:
        return a.antiderivative() + b.antiderivative();
    case Op::S:
        return a.antiderivative() - b.antiderivative();
    case Op::M:
        if (a.p->op == Op::K)
            return a * b.antiderivative();
        if (b.p->op == Op::K)
            return b * a.antiderivative();
        break;
    case Op::Q:
        if (b.p->op == Op::K && b.p->k != 0)
            return a.antiderivative() / b;
        break;
    case Op::Sin:
    case Op::Cos:
    case Op::Exp:
    {
        auto v = aspoly(a);
        if (v.c.size() == 2 && v.c[1] != 0)
        {
            ld k = v.c[1];
            if (p->op == Op::Sin)
                return -nt::cos(a) / k;
            if (p->op == Op::Cos)
                return nt::sin(a) / k;
            return nt::exp(a) / k;
        }
        break;
    }
    default:
        break;
    }
    throw domain_error("unsupported symbolic integral; use NI for definite integral");
}

ld Expr::integrate(ld a, ld b) const
{
    auto f = antiderivative();
    return f(b) - f(a);
}

template <class F> ld diff(F f, ld x, ld h)
{
    if (h <= 0 || x + h == x || x - h == x)
        throw invalid_argument("step");
    return (ld(f(x + h)) - ld(f(x - h))) / (2 * h);
}

template <class F> ld integral(F f, ld a, ld b, int n)
{
    if (n <= 0 || n % 2)
        throw invalid_argument("Simpson even n");
    if (a == b)
        return 0;
    ld h = (b - a) / n, s = ld(f(a)) + ld(f(b));
    for (int i = 1; i < n; ++i)
        s += (i % 2 ? 4 : 2) * ld(f(a + i * h));
    return s * h / 3;
}

template <class F> ld bisect(F f, ld a, ld b, int steps)
{
    ld u = f(a), v = f(b);
    if (u == 0)
        return a;
    if (v == 0)
        return b;
    if (a > b || steps < 1 || !isfinite(u) || !isfinite(v) || (u < 0) == (v < 0))
        throw invalid_argument("root not bracketed");
    for (int i = 0; i < steps; ++i)
    {
        ld c = a / 2 + b / 2, w = f(c);
        if (!isfinite(w))
            throw domain_error("nonfinite");
        if (w == 0 || c == a || c == b)
            return c;
        if ((w < 0) == (u < 0))
        {
            a = c;
            u = w;
        }
        else
            b = c;
    }
    return a / 2 + b / 2;
}

template <class F> auto sum(ll l, ll r, F f) -> typename decay<decltype(f(ll{}))>::type
{
    using T = typename decay<decltype(f(ll{}))>::type;
    T s{};
    for (i128 i = l; i <= r; ++i)
        s += f(ll(i));
    return s;
}

template <class F> auto prod(ll l, ll r, F f) -> typename decay<decltype(f(ll{}))>::type
{
    using T = typename decay<decltype(f(ll{}))>::type;
    T s = 1;
    for (i128 i = l; i <= r; ++i)
        s *= f(ll(i));
    return s;
}

template <class F> ll count(ll l, ll r, F f)
{
    ll s = 0;
    for (i128 i = l; i <= r; ++i)
        if (f(ll(i)))
            s = add(s, 1);
    return s;
}

template <class T> T sum(const vector<T>& a)
{
    return accumulate(a.begin(), a.end(), T{});
}

template <class T> vector<T> prefix(const vector<T>& a)
{
    vector<T> p(1, T{});
    for (auto x : a)
        p.push_back(p.back() + x);
    return p;
}

template <class T> T range(const vector<T>& p, size_t l, size_t r)
{
    if (l > r || r >= p.size())
        throw out_of_range("prefix [l,r)");
    return p[r] - p[l];
}

template <class T> vector<T> uniq(vector<T> a)
{
    sort(a.begin(), a.end());
    a.erase(unique(a.begin(), a.end()), a.end());
    return a;
}

template <class T> bool has(const vector<T>& a, const T& v)
{
    return find(a.begin(), a.end(), v) != a.end();
}

template <class T> ll lb(const vector<T>& a, const T& v)
{
    return lower_bound(a.begin(), a.end(), v) - a.begin();
}

template <class T> ll ub(const vector<T>& a, const T& v)
{
    return upper_bound(a.begin(), a.end(), v) - a.begin();
}

template <class T> T clamp(T x, T a, T b)
{
    if (b < a)
        throw invalid_argument("clamp");
    return min(max(x, a), b);
}

template <class T> vector<T> iota_v(ll n, T first)
{
    if (n < 0)
        throw invalid_argument("size");
    vector<T> v(n);
    for (ll i = 0; i < n; ++i)
    {
        v[i] = first;
        if (i + 1 < n)
            ++first;
    }
    return v;
}

template <class T> bool contains(const set<T>& s, const T& x)
{
    return s.find(x) != s.end();
}

template <class K, class V> bool contains(const map<K, V>& s, const K& x)
{
    return s.find(x) != s.end();
}

template <class T> vector<ll> smaller(const vector<T>& a)
{
    vector<ll> r(a.size());
    for (size_t i = 0; i < a.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            r[i] += a[j] < a[i];
    return r;
}

template <class T> vector<ll> smaller_fast(const vector<T>& a)
{
    auto v = uniq(a);
    if (v.size() >= size_t(numeric_limits<int>::max()))
        throw length_error("BIT");
    BIT t(int(v.size()));
    vector<ll> r;
    for (auto x : a)
    {
        int i = int(lb(v, x)) + 1;
        r.push_back(t.sum(i - 1));
        t.add(i, 1);
    }
    return r;
}

template <class T> void bubble(vector<T>& a)
{
    for (size_t n = a.size(); n > 1; --n)
    {
        bool swapped = false;
        for (size_t i = 1; i < n; ++i)
            if (a[i] < a[i - 1])
            {
                swap(a[i], a[i - 1]);
                swapped = true;
            }
        if (!swapped)
            break;
    }
}

vector<vector<int>> magic(int n)
{
    if (n <= 0 || n % 2 == 0 || n > 46340)
        throw invalid_argument("odd n");
    vector<vi> a(n, vi(n));
    int r = 0, c = n / 2;
    for (int k = 1; k <= n * n; ++k)
    {
        a[r][c] = k;
        int x = (r + n - 1) % n, y = (c + 1) % n;
        if (a[x][y])
            r = (r + 1) % n;
        else
        {
            r = x;
            c = y;
        }
    }
    return a;
}

vector<pii> offsets(int r, bool diamond)
{
    if (r < 0 || r == numeric_limits<int>::max())
        throw invalid_argument("radius");
    vector<pii> v;
    for (ll x = -ll(r); x <= r; ++x)
        for (ll y = -ll(r); y <= r; ++y)
            if (!diamond || abs(x) + abs(y) <= r)
                v.emplace_back(int(x), int(y));
    return v;
}

Grid::Grid(int n, int m, int base) : n(n), m(m), base(base)
{
    if (n < 0 || m < 0)
        throw invalid_argument("grid size");
    a.assign(n, vi(m));
}

bool Grid::has(int x, int y) const
{
    return inside(x, y, n, m, base);
}

bool Grid::mark(int x, int y, int v)
{
    if (!has(x, y))
        return false;
    a[size_t(ll(x) - base)][size_t(ll(y) - base)] = v;
    return true;
}

int Grid::get(int x, int y) const
{
    if (!has(x, y))
        throw out_of_range("grid");
    return a[size_t(ll(x) - base)][size_t(ll(y) - base)];
}

ll Grid::count(int v) const
{
    ll s = 0;
    for (auto& r : a)
        s += std::count(r.begin(), r.end(), v);
    return s;
}

void Grid::paint(int x, int y, const vector<pii>& off, int v)
{
    for (auto d : off)
    {
        ll a = ll(x) + d.first, b = ll(y) + d.second;
        if (a >= numeric_limits<int>::min() && a <= numeric_limits<int>::max() &&
            b >= numeric_limits<int>::min() && b <= numeric_limits<int>::max())
            mark(int(a), int(b), v);
    }
}

BIT::BIT(int n)
{
    if (n < 0)
        throw invalid_argument("BIT size");
    t.assign(size_t(n) + 1, 0);
}

void BIT::add(int i, ll v)
{
    if (i <= 0 || size_t(i) >= t.size())
        throw out_of_range("BIT index");
    for (size_t j = i; j < t.size(); j += j & (~j + 1))
        t[j] = nt::add(t[j], v);
}

ll BIT::sum(int i) const
{
    if (i < 0 || size_t(i) >= t.size())
        throw out_of_range("BIT index");
    ll r = 0;
    for (; i; i -= i & -i)
        r = nt::add(r, t[i]);
    return r;
}

ll BIT::range(int l, int r) const
{
    if (l < 1 || l > r)
        throw out_of_range("BIT range");
    return narrow(i128(sum(r)) - sum(l - 1));
}

DSU::DSU(int n)
{
    if (n < 0)
        throw invalid_argument("DSU size");
    p.resize(n);
    s.assign(n, 1);
    iota(p.begin(), p.end(), 0);
}

int DSU::find(int x)
{
    if (x < 0 || size_t(x) >= p.size())
        throw out_of_range("DSU");
    while (p[x] != x)
    {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}

bool DSU::unite(int x, int y)
{
    x = find(x);
    y = find(y);
    if (x == y)
        return false;
    if (s[x] < s[y])
        swap(x, y);
    p[y] = x;
    s[x] += s[y];
    return true;
}

static size_t cols(const Mat& a)
{
    if (a.empty())
        return 0;
    size_t n = a[0].size();
    for (auto& r : a)
        if (r.size() != n)
            throw invalid_argument("ragged matrix");
    return n;
}

Mat matmul(const Mat& a, const Mat& b)
{
    size_t k = cols(a), m = cols(b);
    if (k != b.size())
        throw invalid_argument("matrix dimensions");
    Mat r(a.size(), vector<ld>(m));
    for (size_t i = 0; i < a.size(); ++i)
        for (size_t j = 0; j < k; ++j)
            for (size_t z = 0; z < m; ++z)
                r[i][z] += a[i][j] * b[j][z];
    return r;
}

Mat transpose(const Mat& a)
{
    Mat r(cols(a), vector<ld>(a.size()));
    for (size_t i = 0; i < a.size(); ++i)
        for (size_t j = 0; j < a[i].size(); ++j)
            r[j][i] = a[i][j];
    return r;
}

ld det(Mat a)
{
    size_t n = cols(a);
    if (n != a.size())
        throw invalid_argument("square matrix");
    ld d = 1;
    for (size_t i = 0; i < n; ++i)
    {
        size_t p = i;
        for (size_t j = i + 1; j < n; ++j)
            if (fabsl(a[j][i]) > fabsl(a[p][i]))
                p = j;
        if (a[p][i] == 0)
            return 0;
        if (p != i)
        {
            swap(a[p], a[i]);
            d = -d;
        }
        d *= a[i][i];
        for (size_t j = i + 1; j < n; ++j)
        {
            ld k = a[j][i] / a[i][i];
            for (size_t z = i + 1; z < n; ++z)
                a[j][z] -= k * a[i][z];
        }
    }
    return d;
}

ld mean(const vector<ld>& a)
{
    if (a.empty())
        throw invalid_argument("empty");
    return sum(a) / a.size();
}

ld variance(const vector<ld>& a)
{
    ld m = mean(a), s = 0;
    for (ld x : a)
        s += (x - m) * (x - m);
    return s / a.size();
}

ld median(vector<ld> a)
{
    if (a.empty())
        throw invalid_argument("empty");
    sort(a.begin(), a.end());
    size_t n = a.size();
    return n % 2 ? a[n / 2] : a[n / 2 - 1] / 2 + a[n / 2] / 2;
}

namespace io
{
bool redirect(const char* a, const char* b)
{
    if (a && !freopen(a, "r", stdin))
        return false;
    if (b && !freopen(b, "w", stdout))
        return false;
    return true;
}

bool exists(const string& p)
{
    struct stat s;
    return ::stat(p.c_str(), &s) == 0;
}

bool isfile(const string& p)
{
    struct stat s;
    if (::stat(p.c_str(), &s))
        return false;
#if NINA_WINDOWS
    return (s.st_mode & _S_IFMT) == _S_IFREG;
#else
    return S_ISREG(s.st_mode);
#endif
}

bool isdir(const string& p)
{
    struct stat s;
    if (::stat(p.c_str(), &s))
        return false;
#if NINA_WINDOWS
    return (s.st_mode & _S_IFMT) == _S_IFDIR;
#else
    return S_ISDIR(s.st_mode);
#endif
}

string read(const string& p)
{
    ifstream f(p, ios::binary);
    if (!f)
        throw runtime_error("open " + p);
    string s((istreambuf_iterator<char>(f)), {});
    if (f.bad())
        throw runtime_error("read " + p);
    return s;
}

void write(const string& p, const string& s, bool append)
{
    ofstream f(p, ios::binary | (append ? ios::app : ios::trunc));
    if (!f)
        throw runtime_error("open " + p);
    f.write(s.data(), streamsize(s.size()));
    f.close();
    if (!f)
        throw runtime_error("write " + p);
}

string name(const string& p)
{
    auto i = p.find_last_of("/\\");
    return i == string::npos ? p : p.substr(i + 1);
}

string parent(const string& p)
{
    auto i = p.find_last_of("/\\");
    return i == string::npos ? "." : p.substr(0, i ? i : 1);
}

string join(const string& a, const string& b)
{
    if (a.empty())
        return b;
    if (b.empty())
        return a;
    return a + ((a.back() == '/' || a.back() == '\\') ? "" : "/") + b;
}

ll size(const string& p)
{
    struct stat s;
    if (::stat(p.c_str(), &s))
        throw runtime_error("stat " + p);
    return narrow(s.st_size);
}

bool rm(const string& p)
{
    return isfile(p) && std::remove(p.c_str()) == 0;
}

bool mv(const string& a, const string& b)
{
    return std::rename(a.c_str(), b.c_str()) == 0;
}

void cp(const string& a, const string& b)
{ // 默认禁止覆盖，避免同文件截断；不是原子操作。
    if (exists(b))
        throw runtime_error("destination exists");
    if (!isfile(a))
        throw runtime_error("not regular source");
    write(b, read(a));
}
} // namespace io

// 快速数论 / 公式 / 拟合模型
bool prime_fast(ll n)
{ // deterministic Miller-Rabin for signed 64-bit positive n
    if (n < 2)
        return false;
    for (ll p : {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37})
        if (n % p == 0)
            return n == p;
    ll d = n - 1;
    int k = 0;
    while (!(d & 1))
    {
        d /= 2;
        ++k;
    }
    for (ll a : {2LL, 325LL, 9375LL, 28178LL, 450775LL, 9780504LL, 1795265022LL})
    {
        if (a % n == 0)
            continue;
        ll x = powmod(a, d, n);
        if (x == 1 || x == n - 1)
            continue;
        bool pass = false;
        for (int j = 1; j < k; ++j)
        {
            x = ll(i128(x) * x % n);
            if (x == n - 1)
            {
                pass = true;
                break;
            }
        }
        if (!pass)
            return false;
    }
    return true;
}

CombMod::CombMod(int n, ll m) : m(m)
{
    if (n < 0 || !prime_fast(m) || n >= m)
        throw invalid_argument("CombMod requires prime m and 0<=n<m");
    f.resize(size_t(n) + 1);
    g.resize(f.size());
    f[0] = 1;
    for (ll i = 1; i <= n; ++i)
        f[i] = ll(i128(f[i - 1]) * i % m);
    g[n] = powmod(f[n], m - 2, m);
    for (int i = n; i > 0; --i)
        g[i - 1] = ll(i128(g[i]) * i % m);
}

ll CombMod::C(int n, int r) const
{
    if (n < 0 || r < 0 || r > n)
        return 0;
    if (size_t(n) >= f.size())
        throw out_of_range("CombMod n");
    return ll(i128(ll(i128(f[n]) * g[r] % m)) * g[n - r] % m);
}

ll CombMod::P(int n, int r) const
{
    if (n < 0 || r < 0 || r > n)
        return 0;
    if (size_t(n) >= f.size())
        throw out_of_range("CombMod n");
    return ll(i128(f[n]) * g[n - r] % m);
}

ll sumN(ll n)
{
    if (n < 0)
        throw invalid_argument("n");
    return narrow(i128(n) * (i128(n) + 1) / 2);
}

ll sumSq(ll n)
{
    if (n < 0)
        throw invalid_argument("n");
    if (n > 4000000)
        throw overflow_error("sumSq");
    return narrow(i128(n) * (n + 1) * (2 * n + 1) / 6);
}

ll sumCube(ll n)
{
    ll x = sumN(n);
    return mul(x, x);
}

ull catalan(int n)
{
    if (n < 0 || n > 36)
        throw invalid_argument("catalan uint64: 0..36");
    u128 c = 1;
    for (int i = 0; i < n; ++i)
        c = c * 2 * (2 * i + 1) / (i + 2);
    return ull(c);
}

ll phi(ll n)
{
    ll r = n;
    for (auto p : factor(n))
        r = r / p.first * (p.first - 1);
    return r;
}

int digits(ll n, int b)
{
    if (b < 2)
        throw invalid_argument("base");
    i128 x = ab(i128(n));
    int d = 1;
    while (x >= b)
    {
        x /= b;
        ++d;
    }
    return d;
}

Seq<ld> Fit::sequence() const
{
    if (!ok)
        throw logic_error("fit failed");
    if (geometric)
        return GP(a, k, base);
    ld x = a, d = k;
    ll b = base;
    return seq(
        [=](ll n)
        {
            return x + (ld(n) - b) * d;
        },
        b);
}

ld Fit::operator()(ll n) const
{
    return sequence()(n);
}

string Fit::text() const
{
    if (!ok)
        return "no fit";
    return num(a) + (geometric ? "*(" : "+(") + num(k) + (geometric ? ")^(n-" : ")*(n-") +
           to_string(base) + ")";
}

ostream& operator<<(ostream& o, const Poly& p)
{
    return o << p.text();
}

Poly fitPoly(const vector<ld>& a, ll base)
{
    if (a.empty())
        throw invalid_argument("empty data");
    auto v = a;
    Poly ans{v[0]}, term{1};
    for (size_t k = 1; k < a.size(); ++k)
    {
        for (size_t i = 0; i < a.size() - k; ++i)
            v[i] = v[i + 1] - v[i];
        term = term * Poly({-ld(base) - ld(k - 1), 1});
        for (auto& t : term.c)
            t /= k;
        ans = ans + term * Poly({v[0]});
    }
    return ans;
}

Poly toPoly(Expr e)
{
    return aspoly(e);
}

Expr simplify(Expr e)
{
    try
    {
        return frompoly(aspoly(e));
    }
    catch (const domain_error&)
    {
        return e;
    }
}

// ==================== MATH OBJECTS / 统一数学对象 ====================

static shared_ptr<const Node> substitute(const shared_ptr<const Node>& p,
                                         const shared_ptr<const Node>& g)
{
    if (!p || p->op == Op::K)
        return p;
    if (p->op == Op::X)
        return g;
    return make_shared<Node>(p->op, p->k, p->n, substitute(p->a, g), substitute(p->b, g));
}

Expr Expr::operator()(Expr g) const
{
    return Expr(substitute(p, g.p));
}

Expr& Expr::operator+=(Expr g)
{
    *this = *this + g;
    return *this;
}

Expr& Expr::operator-=(Expr g)
{
    *this = *this - g;
    return *this;
}

Expr& Expr::operator*=(Expr g)
{
    *this = *this * g;
    return *this;
}

Expr& Expr::operator/=(Expr g)
{
    *this = *this / g;
    return *this;
}

Expr Expr::d() const
{
    return derivative();
}

Expr Expr::prim(ld c) const
{
    return antiderivative() + c;
}

ld Expr::intg(ld a, ld b) const
{
    return integrate(a, b);
}

ld Expr::ni(ld a, ld b, int steps) const
{
    return nt::integral(*this, a, b, steps);
}

Expr Expr::simp() const
{
    return nt::simplify(*this);
}

Poly Expr::poly() const
{
    return nt::toPoly(*this);
}

Expr Expr::tangent(ld a) const
{
    ld y = (*this)(a), m = derivative()(a);
    if (!isfinite(y) || !isfinite(m))
        throw domain_error("nonfinite tangent");
    return m * (var() - a) + y;
}

ld Expr::root(ld a, ld b, int steps) const
{
    return nt::bisect(*this, a, b, steps);
}

vector<ld> Expr::table(ld first, size_t count, ld step) const
{
    vector<ld> values;
    values.reserve(count);
    for (size_t i = 0; i < count; ++i)
        values.push_back((*this)(first + ld(i) * step));
    return values;
}

MSeq::MSeq(Expr formula, ll first) : f(move(formula)), base(first)
{
}

MSeq::MSeq(ld constant) : f(constant), base(1)
{
}

ld MSeq::operator()(ll index) const
{
    if (index < base)
        throw out_of_range("sequence index");
    return f(ld(index));
}

ld MSeq::operator[](ll index) const
{
    return (*this)(index);
}

Expr MSeq::operator()(Expr index) const
{
    return f(index);
}

vector<ld> MSeq::table(ll first, size_t count) const
{
    if (first < base)
        throw out_of_range("sequence index");
    vector<ld> values;
    values.reserve(count);
    for (size_t i = 0; i < count; ++i)
        values.push_back((*this)(narrow(i128(first) + i)));
    return values;
}

vector<ld> MSeq::table(size_t count) const
{
    return table(base, count);
}

pair<bool, ll> MSeq::find(ld value, ll l, ll r) const
{
    if (l < base)
        throw out_of_range("sequence index");
    for (i128 i = l; i <= r; ++i)
        if ((*this)(ll(i)) == value)
            return {true, ll(i)};
    return {false, 0};
}

pair<bool, ll> MSeq::findMono(ld value, ll l, ll r, bool increasing) const
{
    auto a = nt::seq(
        [this](ll i)
        {
            return (*this)(i);
        }, base);
    return a.findMono(value, l, r, increasing);
}

pair<bool, ll> MSeq::findNear(ld value, ll l, ll r, ld eps) const
{
    if (l < base || !isfinite(value) || !isfinite(eps) || eps < 0)
        throw invalid_argument("sequence search");
    for (i128 i = l; i <= r; ++i)
    {
        ld v = (*this)(ll(i));
        if (isfinite(v) && nt::eq(v, value, eps))
            return {true, ll(i)};
    }
    return {false, 0};
}

bool MSeq::contains(ld value, ll l, ll r) const
{
    return find(value, l, r).first;
}

ld MSeq::sum(ll l, ll r) const
{
    if (l < base)
        throw out_of_range("sequence index");
    return nt::sum(l, r, *this);
}

ld MSeq::prod(ll l, ll r) const
{
    if (l < base)
        throw out_of_range("sequence index");
    return nt::prod(l, r, *this);
}

MSeq MSeq::shift(ll k) const
{
    // 新序列同时满足 n>=原下标起点、n+k>=原下标起点。
    ll first = narrow(max(i128(base), i128(base) - k));
    return MSeq(f(var() + ld(k)), first);
}

MSeq MSeq::delta() const
{
    return shift(1) - *this;
}

// 单变量表达式的显示名称从 x 换成 n；不替换 exp 中的 x。
static string indexText(string s)
{
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == 'x' && (i == 0 || !isalnum(static_cast<unsigned char>(s[i - 1]))) &&
            (i + 1 == s.size() || !isalnum(static_cast<unsigned char>(s[i + 1]))))
            s[i] = 'n';
    }
    return s;
}

string MSeq::text() const
{
    return indexText(f.text());
}

MSeq MSeq::ap(ld a, ld d, ll first)
{
    return MSeq(a + d * (var() - ld(first)), first);
}

MSeq MSeq::gp(ld a, ld q, ll first)
{
    return MSeq(a * nt::pow(Expr(q), var() - ld(first)), first);
}

MSeq MSeq::fit(const vector<ld>& values, ll first)
{
    return MSeq(frompoly(fitPoly(values, first)), first);
}

MSeq operator+(MSeq a, MSeq b)
{
    return MSeq(a.f + b.f, max(a.base, b.base));
}

MSeq operator-(MSeq a, MSeq b)
{
    return MSeq(a.f - b.f, max(a.base, b.base));
}

MSeq operator*(MSeq a, MSeq b)
{
    return MSeq(a.f * b.f, max(a.base, b.base));
}

MSeq operator/(MSeq a, MSeq b)
{
    return MSeq(a.f / b.f, max(a.base, b.base));
}

ostream& operator<<(ostream& out, const MSeq& a)
{
    return out << a.text();
}

MSum sigma(ll l, ll r, Expr term)
{
    return {l, r, move(term)};
}

MProd product(ll l, ll r, Expr term)
{
    return {l, r, move(term)};
}

ld MSum::operator()() const
{
    return nt::sum(l, r,
                   [this](ll i)
                   {
                       return term(ld(i));
                   });
}

string MSum::text() const
{
    return "SUM(n=" + to_string(l) + ".." + to_string(r) + ", " + indexText(term.text()) + ")";
}

ld MProd::operator()() const
{
    return nt::prod(l, r,
                    [this](ll i)
                    {
                        return term(ld(i));
                    });
}

string MProd::text() const
{
    return "PROD(n=" + to_string(l) + ".." + to_string(r) + ", " + indexText(term.text()) + ")";
}

ostream& operator<<(ostream& out, const MSum& s)
{
    return out << s.text();
}

ostream& operator<<(ostream& out, const MProd& p)
{
    return out << p.text();
}

void selftest()
{
    auto check = [](bool b)
    {
        if (!b)
            throw runtime_error("selftest failed");
    };
    check(gcd(-12, 18) == 6 && lcm(-12, 18) == 36 && powmod(2, 10, 1000) == 24 &&
          invmod(3, 11) == 4);
    check(floordiv(-7, 3) == -3 && ceildiv(-7, 3) == -2 && square(81) && !square(80) && prime(97));
    check(prime_fast(2305843009213693951LL) && !prime_fast(341550071728321LL) &&
          CombMod(10, 13).C(5, 2) == 10 && sumN(5) == 15 && sumSq(5) == 55 && sumCube(5) == 225 &&
          catalan(5) == 42 && phi(12) == 4 && digits(-123) == 3);
    check(eq(fitPoly({1, 4, 9})(4), 16) && eq(fitAP({2, 5, 8})(4), 11) &&
          eq(fitGP({2, -6, 18})(4), -54));
    check(C(5, 2) == 10 && P(5, 2) == 20 && C(67, 33) == 14226520737620288370ULL &&
          Cmod(5, 2, 6) == 4);
    check(sumAP(2, 3, 5) == 40 && eq(sumGP(2, 3, 3), 26));
    auto a = AP(2, 3);
    check(a(6) == 17 && a.table(4, 3) == vl({11, 14, 17}) && inAP(17, 2, 3) && !inAP(18, 2, 3));
    check(a.find(17, 1, 10) == make_pair(true, ll(6)) &&
          a.findMono(17, 1, 100) == make_pair(true, ll(6)) && !a.findMono(18, 1, 100).first);
    check(GP(2, -3)(4) == -54 && fitAP({2, 5, 8}).ok && fitGP({2, -6, 18}).ok &&
          eq(interp({1, 4, 9}, 4), 16));
    check((Rat(1, 2) + Rat(1, 3)) == Rat(5, 6));
    auto r = quad(1, -3, 2);
    check(r.kind == 2 && eq(r.x[0], 1) && eq(r.x[1], 2));
    check(eq(heron(3, 4, 5), 6) && eq(sind(30), 0.5L));
    Poly p{1, 2, 3};
    check(eq(p.derivative()(2), 14) && eq(p.integrate(0, 1), 3));
    auto x = var();
    mfuc f = 3 * square(x) + 2 * x + 1;
    check(eq(f(3), 34) && eq(sq(x)(3), 9) && sq(3) == 9);
    mfuc shifted = f + 2;
    check(eq(shifted(3), 36));
#if NINA_SYMBOL_X
    mfuc preset = 3 * square(::x) + 2 * ::x + 1;
    check(eq(preset(3), 34));
#endif
    check(eq(f.derivative()(2), 14) && eq(f.integrate(0, 1), 3));
    auto index = var();
    mseq seq1 = 2 + 3 * (index - 1);
    mseq seq2 = square(index);
    check(seq1(6) == 17 && seq1[6] == 17 && seq1.contains(17, 1, 100));
    mseq constant = 5;
    check(constant(3) == 5 && sigma(1, 5, seq1(index))() == 40);
    check(seq1.table(4, 3) == vector<ld>({11, 14, 17}));
    check(seq1.table(3) == vector<ld>({2, 5, 8}));
    check((mseq::ap(1, 2, 0) + 1)(0) == 2);
    check(!seq1.contains(18, 1, 10) && seq1.findNear(17 + 1e-13L, 1, 10).first);
    check(seq1.findMono(17, 1, 100) == make_pair(true, ll(6)));
    check(seq1.sum(1, 5) == 40 && seq2.prod(1, 3) == 36);
    check((seq1 + seq2)(3) == 17 && (seq1 + 2)(3) == 10 && (2 * seq1)(3) == 16);
    check(seq1.delta()(3) == 3 && seq1.shift(-1)(2) == 2);
    check(mseq::gp(2, -3)(4) == -54 && mseq::fit({1, 4, 9, 16})(5) == 25);
    check(sigma(1, 5, square(index))() == 55 && product(1, 5, index)() == 120);
    check(eq(f(x + 1)(2), f(3)) && eq(f.d()(3), 20));
    check(eq(f.tangent(3)(3), f(3)) && eq(f.intg(0, 1), 3));
    check(eq(f.ni(0, 1), 3) && eq((square(x) - 2).root(0, 2), sqrtl(2)));
    check(f.table(0, 3) == vector<ld>({1, 6, 17}));
    check(eq(nt::pow(2, x)(3), 8) && eq(nt::pow(2, x).d()(3), 8 * logl(2)));
    check(eq(nt::pow(x, 2.5L)(4), 32));
    mfuc accum = x;
    accum += 2;
    accum *= 3;
    check(accum(4) == 18);
#if NINA_SYMBOL_N
    mseq presetSeq = 2 + 3 * (::n - 1);
    check(presetSeq(6) == 17);
#endif

    check(eq(nt::sin(x).integrate(0, PI), 2) && eq(nt::sin(x * x).derivative()(1), 2 * cosl(1)));
    check(eq(integral(
                 [](ld t)
                 {
                     return sinl(t);
                 },
                 0, PI),
             2));
    check(sum(1, 5,
              [](ll i)
              {
                  return i * i;
              }) == 55 &&
          prod(1, 4,
               [](ll i)
               {
                   return i;
               }) == 24 &&
          count(1, 6,
                [](ll i)
                {
                    return i % 2 == 0;
                }) == 3);
    check(eq(bisect(
                 [](ld t)
                 {
                     return t * t - 2;
                 },
                 0, 2),
             sqrtl(2)));
    vi v{3, 1, 2, 2, 4};
    check(smaller(v) == smaller_fast(v));
    check(range(prefix(v), 1, 3) == 3);
    bubble(v);
    check(is_sorted(v.begin(), v.end()));
    check(magic(3) == vector<vi>({{8, 1, 6}, {3, 5, 7}, {4, 9, 2}}));
    Grid g(5, 5);
    g.paint(3, 3, offsets(2, true));
    check(g.count(1) == 13 && g.count() == 12);
    g.paint(3, 3, offsets(2, false));
    check(g.count() == 0);
    BIT bit(4);
    bit.add(2, 5);
    check(bit.range(1, 2) == 5);
    DSU d(4);
    check(d.unite(0, 1) && !d.unite(1, 0));
    check(eq(det({{1, 2}, {3, 4}}), -2));
    check(eq(variance({1, 2, 3}), 2.L / 3));
#if NINA_MACROS
    check(SUM64(i, 1, 5, i * i) == 55 && CNT(i, 1, 5, i % 2) == 3);
    SEQ(s, 1, n * n);
    check(TABLE(s, 2, 2) == vl({4, 9}));
    VAR(z);
    EXPR(h, nt::pow(z, 3));
    check(eq(D(h)(2), 12));
#endif
    check(format("{} {:08d} {:.2f} {:#x}", "Nina", -42, 3.14159, 255) ==
          "Nina -0000042 3.14 0xff");
    check(format("{1} {0} {{x}}", 1, 2) == "2 1 {x}");
    check(format("{:*^7}", "hi") == "**hi***");
    check(format("{:#010b}", 5) == "0b00000101");
    check(format("{}", numeric_limits<i128>::min()) == str(numeric_limits<i128>::min()));
    check(repr(vector<vi>{{1, 2}, {3, 4}}) == "{{1, 2}, {3, 4}}");
    check(repr(make_tuple(1, string("a"), vi{2, 3})) == "(1, a, {2, 3})");
    check(repr(map<int, vi>{{1, {2, 3}}}) == "{(1, {2, 3})}");
    check(Mod(7).add(-3, 12, 5) == 0 && Mod(7).mul(-3, 12, 5) == 2);
    int best = 3;
    check(chkmax(best, 5) && !chkmax(best, 4) && best == 5);
    check(chkmin(best, 2) && best == 2);
    bool threw = false;
    try
    {
        format("{} {0}", 1);
    }
    catch (const invalid_argument&)
    {
        threw = true;
    }
    check(threw);
#if NINA_STL_OPS
    set<int> A{1, 2}, B{2, 3};
    check((A | B) == set<int>({1, 2, 3}));
    check((A & B) == set<int>({2}));
    check(::operator-(A, B) == set<int>({1}));
    check((A ^ B) == set<int>({1, 3}));
    check(subset(set<int>{1}, A) && !subset(B, A));
    check(hasKey(A, 2) && hasKey(vi{1, 2}, 2));
    vi vv;
    vv += 5;
    check(vv == vi{5});
#endif
    cout << "Nina v0.6 selftest OK\n";
}
} // namespace nt
