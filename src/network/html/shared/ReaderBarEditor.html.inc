<details class="card" id="reader-bar-editor">
  <summary>Status bars</summary>
  <form id="reader-bar-form" hidden>
    <fieldset id="reader-bar-controls"></fieldset>
    <button type="submit" disabled>Save status bars</button>
  </form>
  <p role="status" id="reader-bar-status"></p>
  <button type="button" id="reader-bar-reload" hidden>Reload status bars</button>
</details>
<script>
(() => {
  const editor = document.getElementById('reader-bar-editor');
  const form = document.getElementById('reader-bar-form');
  const controls = document.getElementById('reader-bar-controls');
  const status = document.getElementById('reader-bar-status');
  const reload = document.getElementById('reader-bar-reload');
  const save = form.querySelector('button[type=submit]');
  const separators = ['•', '–', '|', '·'];
  const extensions = {
    chapterTimeSlots: 9,
    chapterPercentSlots: 4,
    stablePageSlots: 3
  };
  let before, draft, busy = false;
  function slotValue(bar, i) {
    return Object.keys(extensions).find(key => bar[key] & (1 << i)) || String(bar.slots[i]);
  }
  function setSlot(bar, i, value) {
    for (const key of Object.keys(extensions)) {
      if (bar[key]) {
        bar[key] &= ~(1 << i);
        if (!bar[key]) delete bar[key];
      }
    }
    if (Object.hasOwn(extensions, value)) {
      bar[value] = (bar[value] || 0) | (1 << i);
      bar.slots[i] = extensions[value];
    } else {
      bar.slots[i] = Number(value);
    }
  }
  function row(parent, text, input) {
    const label = document.createElement('label');
    label.className = 'setting-row';
    label.append(document.createTextNode(text), input);
    parent.append(label);
  }
  function changed() {
    save.disabled = JSON.stringify(before.display) === JSON.stringify(draft.display) &&
      before.enabled === draft.enabled && ['top', 'bottom'].every(side => {
      const a = before[side], b = draft[side];
      return a.slots.every((_, i) => slotValue(a, i) === slotValue(b, i)) &&
        ['progress','thickness','decimals','batteryStyle','separator','centered','hidden'].every(key => a[key] === b[key]);
    });
    status.textContent = '';
  }
  function checkbox(parent, label, obj, key, preview) {
    const input = document.createElement('input');
    input.type = 'checkbox';
    input.checked = obj[key];
    input.onchange = () => { obj[key] = input.checked; changed(); preview(); };
    row(parent, label, input);
  }
  function select(parent, label, items, value, update, preview) {
    const input = document.createElement('select');
    for (const item of items) {
      const option = new Option(item.label, item.value);
      option.disabled = !!item.disabled;
      input.add(option);
    }
    input.value = value;
    input.onchange = () => { update(input.value); changed(); preview(); };
    row(parent, label, input);
  }
  function render(data) {
    const labels = data.labels;
    controls.replaceChildren();
    checkbox(controls, labels.enabled, draft, 'enabled', () => {});
    const ids = Array.from({length: 10}, (_, i) => String(i));
    if (data.chapterTime) ids.push('chapterTimeSlots');
    ids.push('chapterPercentSlots', 'stablePageSlots');
    const choices = ids.map((value, i) => ({
      value, label: labels.items[i], disabled: !data.clockAvailable && (value === '1' || value === '7')
    }));
    for (const side of ['top', 'bottom']) {
      const bar = draft[side], group = document.createElement('details');
      const heading = document.createElement('summary');
      heading.textContent = labels[side];
      const sample = document.createElement('div');
      sample.className = 'reader-bar-preview';
      const preview = () => {
        sample.replaceChildren();
        sample.hidden = bar.hidden;
        if (bar.hidden) return;
        const percentage = n => n.toFixed(bar.decimals) + '%';
        const battery = [data.showBatteryPercent ? '▰ 84%' : '▰', '▰ 84%', '▰', '84%'][bar.batteryStyle];
        const examples = ['', '9:41', battery, '4 / 12', percentage(39.27), 'Book title', 'Chapter 2',
                          data.datePreview || '', '2h 10m', '8m'];
        const extra = {chapterPercentSlots: percentage(33.33), chapterTimeSlots: '6m', stablePageSlots: '96 / 242'};
        const words = bar.slots.map((_, i) => {
          const v = slotValue(bar, i);
          return (!data.clockAvailable && (v === '1' || v === '7')) ? '' : extra[v] || examples[v];
        });
        const lines = document.createElement('div');
        lines.className = 'reader-bar-lanes';
        const lanes = bar.centered ? [words] : [words.slice(0,3), words.slice(3,4), words.slice(4)];
        for (const lane of lanes) {
          const span = document.createElement('span');
          span.textContent = lane.filter(Boolean).join(bar.centered ? ' ' + separators[bar.separator] + ' ' : ' ');
          lines.append(span);
        }
        sample.append(lines);
        if (bar.progress < 2) {
          const line = document.createElement('div');
          line.style.cssText = 'background:currentColor;width:' + (bar.progress === 0 ? 39 : 33) +
                               '%;height:' + (bar.thickness + 1) * 2 + 'px';
          sample.append(line);
        }
      };
      group.append(heading, sample);
      controls.append(group);
      for (let i = 0; i < 7; i++) {
        select(group, labels.slots[i], choices, slotValue(bar,i), value => setSlot(bar,i,value), preview);
      }
      for (const key of ['progress','thickness','decimals','batteryStyle','separator']) {
        const options = (key === 'separator' ? separators : labels[key]).map((label,value) => ({label,value}));
        select(group, labels[key+'Name'] || labels[key], options, bar[key], value => { bar[key] = Number(value); }, preview);
      }
      for (const key of ['hidden','centered']) checkbox(group, labels[key], bar, key, preview);
      preview();
    }
    if (draft.display) {
      const bar = draft.display;
      const group = document.createElement('details');
      const heading = document.createElement('summary');
      heading.textContent = labels.display;
      const sample = document.createElement('div');
      sample.className = 'reader-bar-preview reader-bar-lanes';
      const preview = () => {
        sample.replaceChildren();
        sample.hidden = !bar.enabled;
        sample.style.fontSize = ['0.85em','1em','1.15em'][bar.textSize];
        const battery = ['▰ 84%', '▰', '84%'][bar.batteryStyle];
        const examples = ['', data.clockAvailable ? '9:41' : '', battery, data.datePreview || ''];
        for (const item of bar.slots) {
          const span = document.createElement('span');
          span.textContent = examples[item];
          sample.append(span);
        }
      };
      group.append(heading, sample);
      controls.append(group);
      checkbox(group, labels.displayEnabled, bar, 'enabled', preview);
      const options = [0,1,2,7].map((id,value) => ({
        value, label:labels.items[id], disabled:!data.clockAvailable && (id === 1 || id === 7)
      }));
      [labels.displayLeft,labels.slots[3],labels.displayRight].forEach((label,i) => {
        select(group, label, options, bar.slots[i], value => { bar.slots[i] = Number(value); }, preview);
      });
      const indexed = names => names.map((label,value) => ({label,value}));
      select(group, labels.batteryStyleName, indexed(labels.batteryStyle.slice(1)), bar.batteryStyle,
             value => { bar.batteryStyle = Number(value); }, preview);
      select(group, labels.textSize, indexed(labels.sizes), bar.textSize,
             value => { bar.textSize = Number(value); }, preview);
      preview();
    }
  }
  async function load() {
    if (busy) return;
    busy = true;
    controls.disabled = save.disabled = reload.disabled = true;
    status.textContent = 'Loading reader bars…';
    try {
      const response = await fetch('/api/reader-bars', {cache:'no-store'});
      if (!response.ok) throw new Error('Could not load reader bars.');
      const data = await response.json();
      before = data.layout;
      draft = JSON.parse(JSON.stringify(before));
      render(data);
      form.hidden = false;
      reload.hidden = true;
      controls.disabled = false;
      status.textContent = '';
    } catch (e) {
      status.textContent = e.message;
      reload.hidden = false;
    } finally { busy = reload.disabled = false; }
  }
  editor.ontoggle = () => { if (editor.open && !before && reload.hidden) load(); };
  reload.onclick = load;
  form.onsubmit = async event => {
    event.preventDefault();
    if (busy || save.disabled) return;
    busy = controls.disabled = save.disabled = true;
    status.textContent = 'Saving…';
    try {
      const response = await fetch('/api/reader-bars', {method:'POST', headers:{'Content-Type':'application/json'},
        body:JSON.stringify({before,after:draft})});
      if (!response.ok) throw new Error((await response.text()) || 'Save failed.');
      before = JSON.parse(JSON.stringify(draft));
      controls.disabled = false;
      status.textContent = 'Status bars saved.';
    } catch (e) {
      status.textContent = e.message + ' Reload the reader bars before editing again.';
      reload.hidden = false;
    } finally { busy = false; }
  };
})();
</script>
