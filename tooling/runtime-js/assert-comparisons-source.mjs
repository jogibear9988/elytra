/** Compose exact compatibility seams into the pinned portable assertion comparator. */
export default function composeAssertComparisons(source) {
  const changes = [
    ['return val1 == val2;', 'return val1 == val2 || (val1 !== val1 && val2 !== val2);'],
    ['var kIsMap = 3;', 'var kIsMap = 3;\nvar kIsError = 4;'],
    [
      `    if (val1.message !== val2.message || val1.name !== val2.name) {
      return false;
    }
  } else if (isArrayBufferView(val1)) {`,
      `    if (!(isNativeError(val2) || val2 instanceof Error)) {
      return false;
    }
    return keyCheck(val1, val2, strict, memos, kIsError);
  } else if (isArrayBufferView(val1)) {`
    ],
    [
      'if (!hasOwnProperty(val2, aKeys[i])) {',
      `if (!hasOwnProperty(val2, aKeys[i]) ||
        (iterationType === kIsError && !propertyIsEnumerable(val2, aKeys[i]))) {`
    ],
    [
      'if (aKeys.length === 0 && (iterationType === kNoIterator',
      'if (iterationType !== kIsError && aKeys.length === 0 && (iterationType === kNoIterator'
    ],
    [
      'function objEquiv(a, b, strict, keys, memos, iterationType) {',
      `function objEquiv(a, b, strict, keys, memos, iterationType) {
  if (iterationType === kIsError) {
    if (hasOwnProperty(a, 'cause') !== hasOwnProperty(b, 'cause')) {
      return false;
    }
    for (const field of ['name', 'message', 'cause', 'errors']) {
      if (!propertyIsEnumerable(b, field) && !innerDeepEqual(a[field], b[field], strict, memos)) {
        return false;
      }
    }
  }
`
    ]
  ];

  for (const [before, after] of changes) {
    if (source.split(before).length !== 2) {
      throw Error('Pinned assert comparisons source changed at ' + before.split('\n')[0]);
    }
    source = source.replace(before, after);
  }
  return source;
}
