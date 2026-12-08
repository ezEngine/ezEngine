
template <typename Container, typename Comparer>
void ezSorting::QuickSort(Container& inout_container, const Comparer& comparer)
{
  if (inout_container.IsEmpty())
    return;

  QuickSort(inout_container, 0, inout_container.GetCount() - 1, comparer);
}

template <typename T, typename Comparer>
void ezSorting::QuickSort(ezArrayPtr<T>& inout_arrayPtr, const Comparer& comparer)
{
  if (inout_arrayPtr.IsEmpty())
    return;

  QuickSort(inout_arrayPtr, 0, inout_arrayPtr.GetCount() - 1, comparer);
}

template <typename Container, typename Comparer>
void ezSorting::InsertionSort(Container& inout_container, const Comparer& comparer)
{
  if (inout_container.IsEmpty())
    return;

  InsertionSort(inout_container, 0, inout_container.GetCount() - 1, comparer);
}

template <typename T, typename Comparer>
void ezSorting::InsertionSort(ezArrayPtr<T>& inout_arrayPtr, const Comparer& comparer)
{
  if (inout_arrayPtr.IsEmpty())
    return;

  InsertionSort(inout_arrayPtr, 0, inout_arrayPtr.GetCount() - 1, comparer);
}

// Quicksort with Hoare partitioning. Recurses into the smaller part and loops on the larger one, which limits the recursion depth to
// O(log n). The private overloads always start at index 0, so for uiStartIndex > 0 the element before the range is a former pivot that
// is not greater than any element in the range.

template <typename Container, typename Comparer>
void ezSorting::QuickSort(Container& inout_container, ezUInt32 uiStartIndex, ezUInt32 uiEndIndex, const Comparer& in_comparer)
{
  while (uiEndIndex > uiStartIndex && uiEndIndex - uiStartIndex > INSERTION_THRESHOLD)
  {
    SelectPivot(inout_container, uiStartIndex, uiEndIndex, in_comparer);

    // the pivot equals the former pivot before the range, so all elements equal to it are the smallest ones and need no sorting
    if (uiStartIndex > 0 && !DoCompare(in_comparer, inout_container[uiStartIndex - 1], inout_container[uiStartIndex]))
    {
      uiStartIndex = PartitionEqual(inout_container, uiStartIndex, uiEndIndex, in_comparer) + 1;
      continue;
    }

    const ezUInt32 uiPivotIndex = Partition(inout_container, uiStartIndex, uiEndIndex, in_comparer);

    if (uiPivotIndex - uiStartIndex < uiEndIndex - uiPivotIndex)
    {
      if (uiPivotIndex > uiStartIndex)
        QuickSort(inout_container, uiStartIndex, uiPivotIndex - 1, in_comparer);

      uiStartIndex = uiPivotIndex + 1;
    }
    else
    {
      if (uiPivotIndex < uiEndIndex)
        QuickSort(inout_container, uiPivotIndex + 1, uiEndIndex, in_comparer);

      uiEndIndex = uiPivotIndex - 1; // uiPivotIndex > uiStartIndex here
    }
  }

  if (uiEndIndex > uiStartIndex)
  {
    InsertionSort(inout_container, uiStartIndex, uiEndIndex, in_comparer);
  }
}

template <typename Container, typename Comparer>
void ezSorting::Sort3(Container& inout_container, ezUInt32 uiA, ezUInt32 uiB, ezUInt32 uiC, const Comparer& comparer)
{
  if (DoCompare(comparer, inout_container[uiB], inout_container[uiA]))
    ezMath::Swap(inout_container[uiB], inout_container[uiA]);

  if (DoCompare(comparer, inout_container[uiC], inout_container[uiB]))
  {
    ezMath::Swap(inout_container[uiC], inout_container[uiB]);

    if (DoCompare(comparer, inout_container[uiB], inout_container[uiA]))
      ezMath::Swap(inout_container[uiB], inout_container[uiA]);
  }
}

template <typename Container, typename Comparer>
void ezSorting::SelectPivot(Container& inout_container, ezUInt32 uiLeft, ezUInt32 uiRight, const Comparer& comparer)
{
  const ezUInt32 uiMid = uiLeft + (uiRight - uiLeft) / 2;

  if (uiRight - uiLeft > NINTHER_THRESHOLD)
  {
    // median of three medians (as in pdqsort), a plain median of three degrades on some structured inputs
    Sort3(inout_container, uiLeft, uiMid, uiRight, comparer);
    Sort3(inout_container, uiLeft + 1, uiMid - 1, uiRight - 1, comparer);
    Sort3(inout_container, uiLeft + 2, uiMid + 1, uiRight - 2, comparer);
    Sort3(inout_container, uiMid - 1, uiMid, uiMid + 1, comparer);
  }
  else
  {
    Sort3(inout_container, uiLeft, uiMid, uiRight, comparer);
  }

  ezMath::Swap(inout_container[uiLeft], inout_container[uiMid]);
}

template <typename Container, typename Comparer>
ezUInt32 ezSorting::PartitionEqual(Container& inout_container, ezUInt32 uiLeft, ezUInt32 uiRight, const Comparer& comparer)
{
  ezUInt32 uiLastEqual = uiLeft;
  for (ezUInt32 i = uiLeft + 1; i <= uiRight; ++i)
  {
    if (!DoCompare(comparer, inout_container[uiLeft], inout_container[i]))
    {
      ++uiLastEqual;
      ezMath::Swap(inout_container[uiLastEqual], inout_container[i]);
    }
  }

  return uiLastEqual;
}

template <typename Container, typename Comparer>
ezUInt32 ezSorting::Partition(Container& inout_container, ezUInt32 uiLeft, ezUInt32 uiRight, const Comparer& comparer)
{
  ezUInt32 i = uiLeft + 1;
  ezUInt32 j = uiRight;
  while (true)
  {
    while (i <= j && DoCompare(comparer, inout_container[i], inout_container[uiLeft]))
      ++i;

    // stops at the pivot at the latest
    while (DoCompare(comparer, inout_container[uiLeft], inout_container[j]))
      --j;

    if (i >= j)
      break;

    ezMath::Swap(inout_container[i], inout_container[j]);
    ++i;
    --j;
  }

  ezMath::Swap(inout_container[uiLeft], inout_container[j]);
  return j;
}


template <typename T, typename Comparer>
void ezSorting::QuickSort(ezArrayPtr<T>& inout_arrayPtr, ezUInt32 uiStartIndex, ezUInt32 uiEndIndex, const Comparer& comparer)
{
  T* ptr = inout_arrayPtr.GetPtr();

  while (uiEndIndex > uiStartIndex && uiEndIndex - uiStartIndex > INSERTION_THRESHOLD)
  {
    SelectPivot(ptr, uiStartIndex, uiEndIndex, comparer);

    if (uiStartIndex > 0 && !DoCompare(comparer, ptr[uiStartIndex - 1], ptr[uiStartIndex]))
    {
      uiStartIndex = PartitionEqual(ptr, uiStartIndex, uiEndIndex, comparer) + 1;
      continue;
    }

    const ezUInt32 uiPivotIndex = Partition(ptr, uiStartIndex, uiEndIndex, comparer);

    if (uiPivotIndex - uiStartIndex < uiEndIndex - uiPivotIndex)
    {
      if (uiPivotIndex > uiStartIndex)
        QuickSort(inout_arrayPtr, uiStartIndex, uiPivotIndex - 1, comparer);

      uiStartIndex = uiPivotIndex + 1;
    }
    else
    {
      if (uiPivotIndex < uiEndIndex)
        QuickSort(inout_arrayPtr, uiPivotIndex + 1, uiEndIndex, comparer);

      uiEndIndex = uiPivotIndex - 1; // uiPivotIndex > uiStartIndex here
    }
  }

  if (uiEndIndex > uiStartIndex)
  {
    InsertionSort(inout_arrayPtr, uiStartIndex, uiEndIndex, comparer);
  }
}

template <typename T, typename Comparer>
ezUInt32 ezSorting::Partition(T* pPtr, ezUInt32 uiLeft, ezUInt32 uiRight, const Comparer& comparer)
{
  const T& pivot = pPtr[uiLeft];
  ezUInt32 i = uiLeft + 1;
  ezUInt32 j = uiRight;
  while (true)
  {
    while (i <= j && DoCompare(comparer, pPtr[i], pivot))
      ++i;

    // stops at the pivot at the latest
    while (DoCompare(comparer, pivot, pPtr[j]))
      --j;

    if (i >= j)
      break;

    ezMath::Swap(pPtr[i], pPtr[j]);
    ++i;
    --j;
  }

  ezMath::Swap(pPtr[uiLeft], pPtr[j]);
  return j;
}


template <typename Container, typename Comparer>
void ezSorting::InsertionSort(Container& inout_container, ezUInt32 uiStartIndex, ezUInt32 uiEndIndex, const Comparer& comparer)
{
  for (ezUInt32 i = uiStartIndex + 1; i <= uiEndIndex; ++i)
  {
    ezUInt32 uiHoleIndex = i;
    while (uiHoleIndex > uiStartIndex && DoCompare(comparer, inout_container[uiHoleIndex], inout_container[uiHoleIndex - 1]))
    {
      ezMath::Swap(inout_container[uiHoleIndex], inout_container[uiHoleIndex - 1]);
      --uiHoleIndex;
    }
  }
}

template <typename T, typename Comparer>
void ezSorting::InsertionSort(ezArrayPtr<T>& inout_arrayPtr, ezUInt32 uiStartIndex, ezUInt32 uiEndIndex, const Comparer& comparer)
{
  T* ptr = inout_arrayPtr.GetPtr();

  for (ezUInt32 i = uiStartIndex + 1; i <= uiEndIndex; ++i)
  {
    ezUInt32 uiHoleIndex = i;
    T valueToInsert = std::move(ptr[uiHoleIndex]);

    while (uiHoleIndex > uiStartIndex && DoCompare(comparer, valueToInsert, ptr[uiHoleIndex - 1]))
    {
      --uiHoleIndex;
    }

    const ezUInt32 uiMoveCount = i - uiHoleIndex;
    if (uiMoveCount > 0)
    {
      ezMemoryUtils::RelocateOverlapped(ptr + uiHoleIndex + 1, ptr + uiHoleIndex, uiMoveCount);
      ezMemoryUtils::MoveConstruct(ptr + uiHoleIndex, std::move(valueToInsert));
    }
    else
    {
      ptr[uiHoleIndex] = std::move(valueToInsert);
    }
  }
}
