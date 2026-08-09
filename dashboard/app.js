/* ZelgionDB Dashboard — Frontend logic */

const API = '/api';
let currentView = 'overview';
let commandHistory = [];
let prevCommands = 0;
let selectedKey = null;

/* --- Navigation --- */
document.querySelectorAll('.nav-item').forEach(item => {
  item.addEventListener('click', e => {
    e.preventDefault();
    const view = item.dataset.view;
    document.querySelectorAll('.nav-item').forEach(n => n.classList.remove('active'));
    document.querySelectorAll('.view').forEach(v => v.classList.remove('active'));
    item.classList.add('active');
    document.getElementById('view-' + view).classList.add('active');
    currentView = view;
    if (view === 'keys') loadKeys();
    if (view === 'queue') loadQueues();
    if (view === 'pubsub') loadChannels();
    if (view === 'overview') startChart();
  });
});

/* --- Stats --- */
async function loadStats() {
  try {
    const res = await fetch(API + '/stats');
    const data = await res.json();
    document.getElementById('stat-keys').textContent = data.key_count;
    document.getElementById('stat-commands').textContent = data.total_commands;
    document.getElementById('stat-connections').textContent = data.total_connections;

    const delta = data.total_commands - prevCommands;
    prevCommands = data.total_commands;
    commandHistory.push(Math.max(0, delta));
    if (commandHistory.length > 60) commandHistory.shift();
    drawChart();
  } catch (e) {
    console.error('Failed to load stats:', e);
  }
}

/* --- Keys --- */
async function loadKeys() {
  try {
    const res = await fetch(API + '/keys');
    const keys = await res.json();
    const list = document.getElementById('keys-list');
    if (!keys.length) {
      list.innerHTML = '<div class="key-item">No keys</div>';
      return;
    }
    list.innerHTML = keys.map(k =>
      `<div class="key-item" data-key="${escapeHtml(k)}"><span class="key-name">${escapeHtml(k)}</span></div>`
    ).join('');
    /* Add click handlers. */
    list.querySelectorAll('.key-item').forEach(item => {
      item.addEventListener('click', () => showKeyDetail(item.dataset.key));
    });
  } catch (e) {
    document.getElementById('keys-list').innerHTML = 'Failed to load keys';
  }
}

async function showKeyDetail(key) {
  selectedKey = key;
  try {
    const res = await fetch(API + '/key/' + encodeURIComponent(key));
    const data = await res.json();
    const detail = document.getElementById('key-detail');
    const content = document.getElementById('key-detail-content');
    if (data.error) {
      content.innerHTML = `<div class="key-detail-row"><span class="key-detail-label">Error</span><span class="key-detail-value">${escapeHtml(data.error)}</span></div>`;
    } else {
      content.innerHTML = `
        <div class="key-detail-row"><span class="key-detail-label">Key</span><span class="key-detail-value">${escapeHtml(data.key)}</span></div>
        <div class="key-detail-row"><span class="key-detail-label">Type</span><span class="key-detail-value">${escapeHtml(data.type)}</span></div>
        <div class="key-detail-row"><span class="key-detail-label">Value</span><span class="key-detail-value">${escapeHtml(data.value)}</span></div>
      `;
    }
    detail.style.display = 'block';
  } catch (e) {
    console.error('Failed to load key detail:', e);
  }
}

document.getElementById('refresh-keys')?.addEventListener('click', loadKeys);

document.getElementById('delete-key')?.addEventListener('click', async () => {
  if (!selectedKey) return;
  if (!confirm('Delete key "' + selectedKey + '"?')) return;
  try {
    await fetch(API + '/key/' + encodeURIComponent(selectedKey), { method: 'DELETE' });
    document.getElementById('key-detail').style.display = 'none';
    selectedKey = null;
    loadKeys();
  } catch (e) {
    alert('Failed to delete key');
  }
});

document.getElementById('key-search')?.addEventListener('input', e => {
  const filter = e.target.value.toLowerCase();
  document.querySelectorAll('.key-item').forEach(item => {
    const name = item.querySelector('.key-name').textContent.toLowerCase();
    item.style.display = name.includes(filter) ? '' : 'none';
  });
});

/* --- Queues --- */
async function loadQueues() {
  try {
    const res = await fetch(API + '/queues');
    const queues = await res.json();
    const list = document.getElementById('queues-list');
    if (!queues.length) {
      list.innerHTML = '<div class="key-item">No active queues</div>';
      return;
    }
    list.innerHTML = queues.map(q =>
      `<div class="key-item">
        <span class="key-name">${escapeHtml(q.name)}</span>
        <span class="queue-badge ${q.status}">${q.status}</span>
      </div>`
    ).join('');
  } catch (e) {
    document.getElementById('queues-list').innerHTML = 'Failed to load queues';
  }
}

document.getElementById('refresh-queues')?.addEventListener('click', loadQueues);

/* --- Pub/Sub Channels --- */
async function loadChannels() {
  try {
    const res = await fetch(API + '/pubsub/channels');
    const channels = await res.json();
    const list = document.getElementById('channels-list');
    if (!channels.length) {
      list.innerHTML = '<div class="key-item">No active channels</div>';
      return;
    }
    list.innerHTML = channels.map(ch =>
      `<div class="key-item">
        <span class="key-name">${escapeHtml(ch.channel)}</span>
        <span class="queue-badge subscribers">${ch.subscribers} subs</span>
      </div>`
    ).join('');
  } catch (e) {
    document.getElementById('channels-list').innerHTML = 'Failed to load channels';
  }
}

document.getElementById('refresh-channels')?.addEventListener('click', loadChannels);

/* --- Chart --- */
function drawChart() {
  const canvas = document.getElementById('chart');
  if (!canvas) return;
  const ctx = canvas.getContext('2d');
  const w = canvas.width, h = canvas.height;
  ctx.clearRect(0, 0, w, h);

  ctx.strokeStyle = '#21262d';
  ctx.lineWidth = 1;
  for (let i = 0; i <= 4; i++) {
    const y = (h / 4) * i;
    ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(w, y); ctx.stroke();
  }

  if (commandHistory.length < 2) return;
  const max = Math.max(...commandHistory, 1);
  const stepX = w / 60;

  ctx.strokeStyle = '#58a6ff';
  ctx.lineWidth = 2;
  ctx.beginPath();
  commandHistory.forEach((v, i) => {
    const x = i * stepX;
    const y = h - (v / max) * h;
    if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
  });
  ctx.stroke();

  ctx.lineTo(commandHistory.length * stepX, h);
  ctx.lineTo(0, h);
  ctx.fillStyle = 'rgba(88, 166, 255, 0.1)';
  ctx.fill();
}

function startChart() {
  loadStats();
}

/* --- Helpers --- */
function escapeHtml(s) {
  const d = document.createElement('div');
  d.textContent = s;
  return d.innerHTML;
}

/* --- Init --- */
loadStats();
setInterval(loadStats, 1000);
