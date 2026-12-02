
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

// The quicksort below partitions with a median-of-three pivot and scans from both ends (Hoare / Sedgewick style). Both scans stop at
// elements equal to the pivot, so many equal elements still split evenly. It recurses into the smaller part and loops on the larger
// one, which limits the recursion depth to O(log n).

template <typename Container, typename Comparer>
void ezSorting::QuickSort(Container& inout_container, ezUInt32 uiStartIndex, ezUInt32 uiEndIndex, const Comparer& in_comparer)
{
  while (uiEndIndex > uiStartIndex && uiEndIndex - uiStartIndex > INSERTION_THRESHOLD)
  {
    const ezUInt32 uiPivotIndex = Partition(inout_container, uiStartIndex, uiEndIndex, in_comparer);

    // the pivot is in its final place, [start, pivot - 1] and [pivot + 1, end] remain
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

      uiEndIndex = uiPivotIndex - 1; // uiPivotIndex > uiStartIndex here, so this can't underflow
    }
  }

  if (uiEndIndex > uiStartIndex)
  {
    InsertionSort(inout_container, uiStartIndex, uiEndIndex, in_comparer);
  }
}

template <typename Container, typename Comparer>
ezUInt32 ezSorting::Partition(Container& inout_container, ezUInt32 uiLeft, ezUInt32 uiRight, const Comparer& comparer)
{
  // Median of three, then move it to uiLeft as the pivot.
  const ezUInt32 uiMid = uiLeft + (uiRight - uiLeft) / 2;
  if (DoCompare(comparer, inout_container[uiMid], inout_container[uiLeft]))
    ezMath::Swap(inout_container[uiMid], inout_container[uiLeft]);
  if (DoCompare(comparer, inout_container[uiRight], inout_container[uiLeft]))
    ezMath::Swap(inout_container[uiRight], inout_container[uiLeft]);
  if (DoCompare(comparer, inout_container[uiRight], inout_container[uiMid]))
    ezMath::Swap(inout_container[uiRight], inout_container[uiMid]);
  ezMath::Swap(inout_container[uiLeft], inout_container[uiMid]);

  ezUInt32 i = uiLeft + 1;
  ezUInt32 j = uiRight;
  while (true)
  {
    while (i <= j && DoCompare(comparer, inout_container[i], inout_container[uiLeft]))
      ++i;

    // stops at uiLeft at the latest, the pivot is not less than itself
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
    const ezUInt32 uiPivotIndex = Partition(ptr, uiStartIndex, uiEndIndex, comparer);

    // the pivot is in its final place, [start, pivot - 1] and [pivot + 1, end] remain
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

      uiEndIndex = uiPivotIndex - 1; // uiPivotIndex > uiStartIndex here, so this can't underflow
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
  // Median of three, then move it to uiLeft as the pivot.
  const ezUInt32 uiMid = uiLeft + (uiRight - uiLeft) / 2;
  if (DoCompare(comparer, pPtr[uiMid], pPtr[uiLeft]))
    ezMath::Swap(pPtr[uiMid], pPtr[uiLeft]);
  if (DoCompare(comparer, pPtr[uiRight], pPtr[uiLeft]))
    ezMath::Swap(pPtr[uiRight], pPtr[uiLeft]);
  if (DoCompare(comparer, pPtr[uiRight], pPtr[uiMid]))
    ezMath::Swap(pPtr[uiRight], pPtr[uiMid]);
  ezMath::Swap(pPtr[uiLeft], pPtr[uiMid]);

  const T& pivot = pPtr[uiLeft];
  ezUInt32 i = uiLeft + 1;
  ezUInt32 j = uiRight;
  while (true)
  {
    while (i <= j && DoCompare(comparer, pPtr[i], pivot))
      ++i;

    // stops at uiLeft at the latest, the pivot is not less than itself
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
