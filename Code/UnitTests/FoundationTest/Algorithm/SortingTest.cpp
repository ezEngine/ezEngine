#include <FoundationTest/FoundationTestPCH.h>

#include <Foundation/Containers/DynamicArray.h>

namespace
{
  struct CustomComparer
  {
    EZ_ALWAYS_INLINE bool Less(ezInt32 a, ezInt32 b) const { return a > b; }

    // Comparision via operator. Sorting algorithm should prefer Less operator
    bool operator()(ezInt32 a, ezInt32 b) const { return a < b; }
  };
} // namespace

EZ_CREATE_SIMPLE_TEST(Algorithm, Sorting)
{
  ezDynamicArray<ezInt32> a1;

  for (ezUInt32 i = 0; i < 2000; ++i)
  {
    a1.PushBack(rand() % 100000);
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "QuickSort")
  {
    ezDynamicArray<ezInt32> a2 = a1;

    ezSorting::QuickSort(a1, CustomComparer()); // quicksort uses insertion sort for partitions smaller than 16 elements

    for (ezUInt32 i = 1; i < a1.GetCount(); ++i)
    {
      EZ_TEST_BOOL(a1[i - 1] >= a1[i]);
    }

    ezArrayPtr<ezInt32> arrayPtr = a2;
    ezSorting::QuickSort(arrayPtr, CustomComparer()); // quicksort uses insertion sort for partitions smaller than 16 elements

    for (ezUInt32 i = 1; i < arrayPtr.GetCount(); ++i)
    {
      EZ_TEST_BOOL(arrayPtr[i - 1] >= arrayPtr[i]);
    }
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "QuickSort - Lambda")
  {
    ezDynamicArray<ezInt32> a2 = a1;
    ezSorting::QuickSort(a2, [](const auto& a, const auto& b)
      { return a > b; });

    for (ezUInt32 i = 1; i < a2.GetCount(); ++i)
    {
      EZ_TEST_BOOL(a2[i - 1] >= a2[i]);
    }
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "QuickSort - Patterns")
  {
    const ezUInt32 sizes[] = {0, 1, 2, 3, 16, 17, 18, 128, 129, 130, 1000, 20000};
    const ezUInt32 uiNumPatterns = 8;

    for (ezUInt32 uiSize : sizes)
    {
      for (ezUInt32 uiPattern = 0; uiPattern < uiNumPatterns; ++uiPattern)
      {
        ezDynamicArray<ezInt32> data;
        data.SetCount(uiSize);

        for (ezUInt32 i = 0; i < uiSize; ++i)
        {
          switch (uiPattern)
          {
            case 0: // random
              data[i] = rand() % 100000;
              break;
            case 1: // sorted
              data[i] = i;
              break;
            case 2: // reversed
              data[i] = uiSize - i;
              break;
            case 3: // few distinct values
              data[i] = rand() % 4;
              break;
            case 4: // all equal
              data[i] = 7;
              break;
            case 5: // organ pipe
              data[i] = i < uiSize / 2 ? i : uiSize - i;
              break;
            case 6: // sawtooth
              data[i] = i % 100;
              break;
            case 7: // sorted with a few random values
              data[i] = (i % 50 == 0) ? rand() % 100000 : i;
              break;
          }
        }

        ezInt64 iSum = 0;
        for (ezInt32 iValue : data)
          iSum += iValue;

        ezDynamicArray<ezInt32> sortedContainer = data;
        ezSorting::QuickSort(sortedContainer, ezCompareHelper<ezInt32>());

        ezDynamicArray<ezInt32> sortedArray = data;
        ezArrayPtr<ezInt32> arrayPtr = sortedArray;
        ezSorting::QuickSort(arrayPtr, ezCompareHelper<ezInt32>());

        ezInt64 iSumContainer = 0;
        ezInt64 iSumArray = 0;
        bool bSorted = true;
        for (ezUInt32 i = 0; i < uiSize; ++i)
        {
          iSumContainer += sortedContainer[i];
          iSumArray += sortedArray[i];

          if (sortedContainer[i] != sortedArray[i] || (i > 0 && sortedArray[i - 1] > sortedArray[i]))
            bSorted = false;
        }

        EZ_TEST_BOOL_MSG(bSorted, "Size %u, pattern %u", uiSize, uiPattern);
        EZ_TEST_INT(iSumContainer, iSum);
        EZ_TEST_INT(iSumArray, iSum);
      }
    }
  }
}
