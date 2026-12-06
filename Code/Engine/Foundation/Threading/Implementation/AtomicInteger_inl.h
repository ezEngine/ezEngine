
template <typename T>
EZ_ALWAYS_INLINE ezAtomicInteger<T>::ezAtomicInteger()
  : m_iValue(0)
{
}

template <typename T>
EZ_ALWAYS_INLINE ezAtomicInteger<T>::ezAtomicInteger(T value)
  : m_iValue(static_cast<UnderlyingType>(value))
{
}

template <typename T>
EZ_ALWAYS_INLINE ezAtomicInteger<T>::ezAtomicInteger(const ezAtomicInteger<T>& value)
  : m_iValue(value.m_iValue.load())
{
}

template <typename T>
EZ_ALWAYS_INLINE ezAtomicInteger<T>& ezAtomicInteger<T>::operator=(const T value)
{
  Set(value);
  return *this;
}

template <typename T>
EZ_ALWAYS_INLINE ezAtomicInteger<T>& ezAtomicInteger<T>::operator=(const ezAtomicInteger<T>& value)
{
  m_iValue.store(value.m_iValue.load());
  return *this;
}

template <typename T>
EZ_ALWAYS_INLINE T ezAtomicInteger<T>::Increment()
{
  // fetch_add wraps around, so the result is computed unsigned as well (signed overflow would be undefined behavior)
  using Unsigned = std::make_unsigned_t<UnderlyingType>;
  return static_cast<T>(static_cast<UnderlyingType>(static_cast<Unsigned>(m_iValue.fetch_add(1)) + 1u));
}

template <typename T>
EZ_ALWAYS_INLINE T ezAtomicInteger<T>::Decrement()
{
  using Unsigned = std::make_unsigned_t<UnderlyingType>;
  return static_cast<T>(static_cast<UnderlyingType>(static_cast<Unsigned>(m_iValue.fetch_sub(1)) - 1u));
}

template <typename T>
EZ_ALWAYS_INLINE T ezAtomicInteger<T>::PostIncrement()
{
  return static_cast<T>(m_iValue.fetch_add(1));
}

template <typename T>
EZ_ALWAYS_INLINE T ezAtomicInteger<T>::PostDecrement()
{
  return static_cast<T>(m_iValue.fetch_sub(1));
}

template <typename T>
EZ_ALWAYS_INLINE void ezAtomicInteger<T>::Add(T x)
{
  m_iValue.fetch_add(static_cast<UnderlyingType>(x));
}

template <typename T>
EZ_ALWAYS_INLINE void ezAtomicInteger<T>::Subtract(T x)
{
  m_iValue.fetch_sub(static_cast<UnderlyingType>(x));
}

template <typename T>
EZ_ALWAYS_INLINE void ezAtomicInteger<T>::And(T x)
{
  m_iValue.fetch_and(static_cast<UnderlyingType>(x));
}

template <typename T>
EZ_ALWAYS_INLINE void ezAtomicInteger<T>::Or(T x)
{
  m_iValue.fetch_or(static_cast<UnderlyingType>(x));
}

template <typename T>
EZ_ALWAYS_INLINE void ezAtomicInteger<T>::Xor(T x)
{
  m_iValue.fetch_xor(static_cast<UnderlyingType>(x));
}

template <typename T>
EZ_ALWAYS_INLINE void ezAtomicInteger<T>::Min(T x)
{
  const UnderlyingType value = static_cast<UnderlyingType>(x);
  UnderlyingType current = m_iValue.load();
  while (value < current && !m_iValue.compare_exchange_weak(current, value))
  {
    // compare_exchange_weak updated 'current', try again
  }
}

template <typename T>
EZ_ALWAYS_INLINE void ezAtomicInteger<T>::Max(T x)
{
  const UnderlyingType value = static_cast<UnderlyingType>(x);
  UnderlyingType current = m_iValue.load();
  while (value > current && !m_iValue.compare_exchange_weak(current, value))
  {
    // compare_exchange_weak updated 'current', try again
  }
}

template <typename T>
EZ_ALWAYS_INLINE T ezAtomicInteger<T>::Set(T x)
{
  return static_cast<T>(m_iValue.exchange(static_cast<UnderlyingType>(x)));
}

template <typename T>
EZ_ALWAYS_INLINE bool ezAtomicInteger<T>::TestAndSet(T expected, T x)
{
  UnderlyingType expectedValue = static_cast<UnderlyingType>(expected);
  return m_iValue.compare_exchange_strong(expectedValue, static_cast<UnderlyingType>(x));
}

template <typename T>
EZ_ALWAYS_INLINE T ezAtomicInteger<T>::CompareAndSwap(T expected, T x)
{
  // On failure compare_exchange_strong writes the current value into expectedValue, on success it already is the previous value.
  UnderlyingType expectedValue = static_cast<UnderlyingType>(expected);
  m_iValue.compare_exchange_strong(expectedValue, static_cast<UnderlyingType>(x));
  return static_cast<T>(expectedValue);
}

template <typename T>
EZ_ALWAYS_INLINE ezAtomicInteger<T>::operator T() const
{
  return static_cast<T>(m_iValue.load());
}

//////////////////////////////////////////////////////////////////////////

EZ_ALWAYS_INLINE ezAtomicBool::ezAtomicBool() = default;
EZ_ALWAYS_INLINE ezAtomicBool::~ezAtomicBool() = default;

EZ_ALWAYS_INLINE ezAtomicBool::ezAtomicBool(bool value)
{
  Set(value);
}

EZ_ALWAYS_INLINE ezAtomicBool::ezAtomicBool(const ezAtomicBool& rhs)
{
  Set(static_cast<bool>(rhs));
}

EZ_ALWAYS_INLINE bool ezAtomicBool::Set(bool value)
{
  return m_iAtomicInt.Set(value ? 1 : 0) != 0;
}

EZ_ALWAYS_INLINE void ezAtomicBool::operator=(bool value)
{
  Set(value);
}

EZ_ALWAYS_INLINE void ezAtomicBool::operator=(const ezAtomicBool& rhs)
{
  Set(static_cast<bool>(rhs));
}

EZ_ALWAYS_INLINE ezAtomicBool::operator bool() const
{
  return static_cast<ezInt32>(m_iAtomicInt) != 0;
}

EZ_ALWAYS_INLINE bool ezAtomicBool::TestAndSet(bool bExpected, bool bNewValue)
{
  return m_iAtomicInt.TestAndSet(bExpected ? 1 : 0, bNewValue ? 1 : 0) != 0;
}
