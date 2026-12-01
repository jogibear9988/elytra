/** Snapshot collection membership before a descendant's getters can mutate it. */
export default function createCollectionSnapshots() {
  const apply = Reflect.apply;
  const mapEach = Map.prototype.forEach;
  const setEach = Set.prototype.forEach;

  function mapEntries(source, count) {
    const entries = [];
    apply(mapEach, source, [
      (value, key) => {
        count(2);
        entries[entries.length] = [key, value];
      }
    ]);
    return entries;
  }

  function setValues(source, count) {
    const values = [];
    apply(setEach, source, [
      (value) => {
        count(1);
        values[values.length] = value;
      }
    ]);
    return values;
  }

  return { mapEntries, setValues };
}
