// The members of std::vector<T, A>; see vector.
  static_assert(is_trivially_destructible<T>::value, "inetcc: elements with a destructor are not supported");
  // A limit, not an allocation. Elements that contain vectors are huge; one less than a
  // power of 8 of them keeps the way to each short.
  static constexpr size_t cap = sizeof(T) < (size_t(1) << 27) ? (size_t(1) << 27) / sizeof(T)
                                : sizeof(T) < (size_t(1) << 44) ? (1 << 18) - 1 : sizeof(T) < (size_t(1) << 56) ? (1 << 12) - 1 : 3;
  size_t n;
  union { T d[cap]; };

  template <class It> _INET void append(It a, It b) { for (; a != b; ++a) push_back(*a); }
  _INET void copy(const vector &o) {
    if constexpr (__inet_plain<T>::value) __inet_copy(d, o.d);
    else for (size_t i = 0; i < o.n; i++) d[i] = o.d[i]; // it may have its own way to be copied
  }

public:
  using value_type = T;
  using allocator_type = A;
  using size_type = size_t;
  using difference_type = ptrdiff_t;
  using reference = T &;
  using const_reference = const T &;
  using pointer = T *;
  using const_pointer = const T *;
  using iterator = T *;
  using const_iterator = const T *;
  using reverse_iterator = __inet_reverse<T>;
  using const_reverse_iterator = __inet_reverse<const T>;

  _INET vector() : n(0) {}
  _INET explicit vector(size_t k) : n(0) { resize(k); }
  _INET vector(size_t k, const T &x) : n(0) { resize(k, x); }
  _INET vector(initializer_list<T> l) : n(0) { append(l.begin(), l.end()); }
  template <class It, class = typename iterator_traits<It>::iterator_category>
  _INET vector(It a, It b) : n(0) { append(a, b); }
  _INET vector(const vector &o) : n(o.n) { copy(o); }
  _INET vector(vector &&o) : n(o.n) { __inet_move(d, o.d); o.n = 0; }
  _INET vector &operator=(const vector &o) { n = o.n; copy(o); return *this; }
  _INET vector &operator=(vector &&o) { size_t k = o.n; o.n = 0; n = k; __inet_move(d, o.d); return *this; }
  _INET vector &operator=(initializer_list<T> l) { assign(l); return *this; }

  _INET size_t size() const { return n; }
  _INET bool empty() const { return n == 0; }
  _INET size_t max_size() const { return cap; }
  _INET void reserve(size_t) {}
  _INET void shrink_to_fit() {}

  _INET T &operator[](size_t i) { return d[__inet_index(i, n)]; }
  _INET const T &operator[](size_t i) const { return d[__inet_index(i, n)]; }
  _INET T &at(size_t i) { return d[__inet_index(i, n)]; }
  _INET const T &at(size_t i) const { return d[__inet_index(i, n)]; }
  _INET T &front() { return (*this)[0]; }
  _INET const T &front() const { return (*this)[0]; }
  _INET T &back() { return (*this)[n - 1]; }
  _INET const T &back() const { return (*this)[n - 1]; }
  _INET T *data() { return d; }
  _INET const T *data() const { return d; }

  _INET T *begin() { return d; }
  _INET T *end() { return d + n; }
  _INET const T *begin() const { return d; }
  _INET const T *end() const { return d + n; }
  _INET const T *cbegin() const { return d; }
  _INET const T *cend() const { return d + n; }
  _INET reverse_iterator rbegin() { return reverse_iterator(end()); }
  _INET reverse_iterator rend() { return reverse_iterator(begin()); }
  _INET const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
  _INET const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }

  _INET void push_back(const T &x) { push_back(T(x)); }
  _INET void push_back(T &&x) { T v = static_cast<T &&>(x); d[n] = static_cast<T &&>(v); n = n + 1; }
  template <class... Args> _INET T &emplace_back(Args &&...a) { push_back(T(static_cast<Args &&>(a)...)); return d[n - 1]; }
  _INET void pop_back() { n = __inet_index(n - 1, n); } // stops if the vector is empty
  _INET void clear() { n = 0; }
  _INET void resize(size_t k) { resize(k, T()); }
  _INET void resize(size_t k, const T &x) {
    T v = x;
    for (size_t i = n; i < k; i++) d[i] = v;
    n = k;
  }
  _INET void assign(size_t k, const T &x) { T v = x; n = 0; resize(k, v); }
  _INET void assign(initializer_list<T> l) { n = 0; append(l.begin(), l.end()); }
  template <class It, class = typename iterator_traits<It>::iterator_category>
  _INET void assign(It a, It b) { n = 0; append(a, b); }

  _INET T *insert(const T *p, const T &x) {
    T v = x;
    size_t at = p - d;
    for (size_t i = n; i > at; i--) d[i] = static_cast<T &&>(d[i - 1]);
    d[at] = static_cast<T &&>(v);
    n = n + 1;
    return d + at;
  }
  _INET T *erase(const T *p) { return erase(p, p + 1); }
  _INET T *erase(const T *a, const T *b) {
    size_t at = a - d, gone = b - a;
    for (size_t i = at; i + gone < n; i++) d[i] = static_cast<T &&>(d[i + gone]);
    n = n - gone;
    return d + at;
  }
  _INET void swap(vector &o) { vector t(static_cast<vector &&>(o)); o = static_cast<vector &&>(*this); *this = static_cast<vector &&>(t); }
