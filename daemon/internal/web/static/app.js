const state = {
  pool: { providers: [], keys: [], routes: [] },
  voices: [],
  npcs: [],
  selectedNPC: null,
  posts: [],
  news: [],
  gossip: [],
  config: {},
};

const api = async (url, opts = {}) => {
  const res = await fetch(url, {
    headers: { 'Content-Type': 'application/json' },
    ...opts,
  });
  const txt = await res.text();
  let data = {};
  try { data = JSON.parse(txt); } catch { data = { raw: txt }; }
  if (!res.ok) throw new Error(data.error || txt || res.statusText);
  return data;
};

// Tabs
document.querySelectorAll('.tab').forEach(btn => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('.tab').forEach(b => b.classList.remove('active'));
    document.querySelectorAll('.tab-panel').forEach(p => p.classList.remove('active'));
    btn.classList.add('active');
    document.getElementById('tab-' + btn.dataset.tab).classList.add('active');
  });
});

// WebSocket live updates
function connectWS() {
  const proto = location.protocol === 'https:' ? 'wss:' : 'ws:';
  const ws = new WebSocket(`${proto}//${location.host}/ws`);
  ws.onmessage = (ev) => {
    try {
      const msg = JSON.parse(ev.data);
      if (msg.type === 'hud_state') renderHUD(msg.data);
      if (msg.type === 'ipc_status') {
        const dot = document.getElementById('ipcDot');
        const txt = document.getElementById('ipcStatus');
        dot.classList.toggle('online', !!msg.data.connected);
        txt.textContent = msg.data.connected
          ? 'Conectado ao GTA VI (LeonidaAlive.asi)'
          : 'Daemon ativo • Aguardando jogo (GTA VI 1.0.2.1)';
      }
      if (msg.type === 'world_sim' || msg.type === 'phone_sync') {
        loadWorldData();
        loadNPCs();
      }
      if (msg.type === 'key_health') {
        state.pool = msg.data;
        renderKeys();
      }
    } catch {}
  };
  ws.onclose = () => setTimeout(connectWS, 2000);
}

function renderHUD(h) {
  const phaseEl = document.getElementById('pillPhase');
  const metaEl = document.getElementById('pillMeta');
  const vuEl = document.getElementById('vuFill');
  const labels = {
    idle: 'PRONTO',
    recording: 'GRAVANDO',
    transcribing: 'TRANSCREVENDO',
    thinking: 'PENSANDO',
    speaking: 'FALANDO',
    error: 'FALLBACK / ERRO',
  };
  phaseEl.textContent = labels[h.phase] || h.phase;
  vuEl.style.width = Math.round((h.vu_level || 0) * 100) + '%';
  if (h.phase === 'recording') {
    metaEl.textContent = `${h.target_name || 'NPC'} • ${(h.duration_sec || 0).toFixed(1)}s`;
  } else if (h.phase === 'transcribing') {
    metaEl.textContent = 'Convertendo voz PT-BR...';
  } else if (h.phase === 'thinking') {
    metaEl.textContent = `${h.target_name}: "${h.transcript || ''}"`;
  } else if (h.phase === 'speaking') {
    metaEl.textContent = `${h.target_name} (${h.humor || h.mood || 'neutro'} • ${h.latency_ms || 0}ms): ${h.subtitle || ''}`;
  } else if (h.phase === 'ambient') {
    metaEl.textContent = `[Rua] ${h.target_name || 'NPCs'}: ${h.subtitle || ''}`;
  } else if (h.phase === 'error') {
    metaEl.textContent = h.error_text || 'Erro';
  } else {
    metaEl.textContent = 'Segure Numpad 2 para falar';
  }
}

async function loadAll() {
  const [cfg, pool, mics, voices] = await Promise.all([
    api('/api/config'),
    api('/api/keys'),
    api('/api/mics'),
    api('/api/voices'),
  ]);
  state.config = cfg;
  state.pool = pool;
  state.voices = voices.voices || [];
  renderConfig(cfg, mics.devices || []);
  renderProvidersAndKeys();
  renderVoices();
  await Promise.all([loadNPCs(), loadWorldData()]);
}

function renderConfig(cfg, mics) {
  document.getElementById('densitySlider').value = cfg.city_life_density ?? 45;
  document.getElementById('densityVal').textContent = (cfg.city_life_density ?? 45) + '%';
  document.getElementById('ambientVoiceChk').checked = cfg.ambient_voice_enabled !== false;
  document.getElementById('volSlider').value = Math.round((cfg.master_volume ?? 1) * 100);
  document.getElementById('volVal').textContent = Math.round((cfg.master_volume ?? 1) * 100) + '%';
  document.getElementById('langSelect').value = cfg.language || 'pt-BR';

  const micSel = document.getElementById('micSelect');
  micSel.innerHTML = mics.map(m => `<option value="${m.id}">${m.name}</option>`).join('');
  micSel.value = String(cfg.mic_device_id ?? -1);
}

function renderProvidersAndKeys() {
  const provSel = document.getElementById('keyProvider');
  provSel.innerHTML = (state.pool.providers || [])
    .filter(p => p.requires_key)
    .map(p => `<option value="${p.id}">${p.display_name}</option>`).join('');
  const discSel = document.getElementById('discoverProvSel');
  if (discSel) {
    discSel.innerHTML = (state.pool.providers || [])
      .map(p => `<option value="${p.id}">${p.display_name}</option>`).join('');
  }
  renderKeys();
  renderRouting();
}

function renderKeys() {
  const keys = state.pool.keys || [];
  const wrap = document.getElementById('keysTable');
  if (keys.length === 0) {
    wrap.innerHTML = '<p class="muted">Nenhuma chave cadastrada ainda. Adicione uma ou mais chaves acima (Gemini, Groq, OpenRouter, DeepSeek, ElevenLabs...).</p>';
    return;
  }
  wrap.innerHTML = `<table>
    <thead><tr><th>Provedor</th><th>Rótulo</th><th>Chave</th><th>Status</th><th>Latência</th><th>OK / Erro</th><th>Ações</th></tr></thead>
    <tbody>
      ${keys.map(k => {
        const cls = k.status === 'HEALTHY' ? 'badge-ok' : (k.status === 'COOLDOWN' ? 'badge-warn' : 'badge-err');
        const stTxt = k.cooldown_left_s > 0 ? `${k.status} (${k.cooldown_left_s}s)` : k.status;
        return `<tr>
          <td>${k.provider_id}</td>
          <td>${k.label}</td>
          <td><code>${k.masked_key}</code></td>
          <td><span class="badge ${cls}">${stTxt}</span><div class="muted">${k.last_error || ''}</div></td>
          <td>${k.last_latency_ms || 0} ms</td>
          <td>${k.success_count} / ${k.error_count}</td>
          <td>
            <button class="btn-secondary" onclick="toggleKey(${k.id}, ${!k.enabled})">${k.enabled ? 'Pausar' : 'Ativar'}</button>
            <button class="btn-danger" onclick="deleteKey(${k.id})">Excluir</button>
          </td>
        </tr>`;
      }).join('')}
    </tbody>
  </table>`;
}

function renderRouting() {
  const routes = state.pool.routes || [];
  const provOpts = (sel) => (state.pool.providers || []).map(p =>
    `<option value="${p.id}" ${p.id === sel ? 'selected' : ''}>${p.display_name}</option>`).join('');
  document.getElementById('routingTable').innerHTML = `<table>
    <thead><tr><th>Papel</th><th>Provedor Principal</th><th>Modelo Principal</th><th>Fallback</th><th>Modelo Fallback</th><th></th></tr></thead>
    <tbody>
      ${routes.map(r => `<tr>
        <td><strong>${r.role}</strong></td>
        <td><select id="rp-${r.role}">${provOpts(r.primary_provider)}</select></td>
        <td><input list="discoveredModelsList" id="rm-${r.role}" value="${r.primary_model}" /></td>
        <td><select id="fp-${r.role}">${provOpts(r.fallback_provider)}</select></td>
        <td><input list="discoveredModelsList" id="fm-${r.role}" value="${r.fallback_model}" /></td>
        <td><button class="btn-secondary" onclick="saveRoute('${r.role}')">Aplicar</button></td>
      </tr>`).join('')}
    </tbody>
  </table>`;
}

window.toggleKey = async (id, enabled) => {
  await api(`/api/keys/${id}/toggle`, { method: 'POST', body: JSON.stringify({ enabled }) });
  state.pool = await api('/api/keys');
  renderKeys();
};
window.deleteKey = async (id) => {
  await api(`/api/keys/${id}`, { method: 'DELETE' });
  state.pool = await api('/api/keys');
  renderKeys();
};
window.saveRoute = async (role) => {
  await api('/api/routing', {
    method: 'POST',
    body: JSON.stringify({
      role,
      primary_provider: document.getElementById(`rp-${role}`).value,
      primary_model: document.getElementById(`rm-${role}`).value,
      fallback_provider: document.getElementById(`fp-${role}`).value,
      fallback_model: document.getElementById(`fm-${role}`).value,
    }),
  });
};

function renderVoices() {
  const wrap = document.getElementById('voicesList');
  wrap.innerHTML = state.voices.map(v => `
    <div class="item-box">
      <strong>${v.display_name}</strong>
      <div class="muted">${v.provider} • ID: <code>${v.provider_voice_id}</code> • ${v.gender} • ${v.accent}</div>
      <div class="muted" style="margin:6px 0;">${v.style_prompt || ''}</div>
      <div class="inline-row">
        <button class="btn-secondary" onclick="previewVoice('${v.id}')">Ouvir Prévia</button>
        ${v.is_custom ? `<button class="btn-danger" onclick="deleteVoice('${v.id}')">Remover</button>` : ''}
      </div>
    </div>
  `).join('');
}

window.previewVoice = async (id) => {
  const st = document.getElementById('voicePreviewStatus');
  st.textContent = 'Gerando prévia...';
  try {
    const text = document.getElementById('previewText').value;
    const res = await fetch(`/api/voices/${encodeURIComponent(id)}/preview?text=${encodeURIComponent(text)}`);
    if (!res.ok) throw new Error(await res.text());
    const blob = await res.blob();
    const player = document.getElementById('voicePlayer');
    player.src = URL.createObjectURL(blob);
    player.play();
    st.textContent = 'Reproduzindo prévia de ' + id;
  } catch (e) {
    st.textContent = 'Erro na prévia: ' + e.message;
  }
};

window.deleteVoice = async (id) => {
  await api(`/api/voices/${encodeURIComponent(id)}`, { method: 'DELETE' });
  const v = await api('/api/voices');
  state.voices = v.voices || [];
  renderVoices();
};

async function loadNPCs() {
  const data = await api('/api/npcs');
  state.npcs = data.npcs || [];
  const list = document.getElementById('npcList');
  list.innerHTML = state.npcs.map(n => `
    <div class="item-box clickable" onclick="selectNPC('${n.id}')">
      <strong>${n.name}</strong> <span class="badge badge-ok">${n.current_mood}</span>
      <div class="muted">${n.occupation} • ${n.last_zone}</div>
      <div class="muted">${n.status_label}</div>
    </div>
  `).join('');

  const smsSel = document.getElementById('smsNpcSelect');
  const prev = smsSel.value;
  smsSel.innerHTML = state.npcs.map(n => `<option value="${n.id}">${n.name}</option>`).join('');
  if (prev) smsSel.value = prev;
  if (smsSel.value) loadSMS(smsSel.value);

  if (state.selectedNPC) selectNPC(state.selectedNPC);
}

window.selectNPC = async (id) => {
  state.selectedNPC = id;
  const data = await api(`/api/npcs/${encodeURIComponent(id)}`);
  const n = data.npc;
  const mems = data.memories || [];
  const vOpts = state.voices.map(v => `<option value="${v.id}" ${v.id === n.voice_profile_id ? 'selected' : ''}>${v.display_name}</option>`).join('');
  document.getElementById('npcInspector').innerHTML = `
    <h2>${n.name} <span class="badge badge-ok">${n.status_label}</span></h2>
    <p class="muted">${n.occupation} • Zona: ${n.last_zone} • Humor: <strong>${n.current_mood}</strong></p>
    <p>${n.bio}</p>
    <div class="item-box" style="margin-bottom:10px;">
      <strong>Pensamento Interno:</strong> <em>"${n.current_thought || '...'}"</em>
    </div>
    <div class="grid-2" style="margin-bottom:12px;">
      <div>Amizade (${Math.round(n.friendship)})<div class="bar-bg"><div class="bar-fill" style="width:${Math.max(0,n.friendship)}%"></div></div></div>
      <div>Confiança (${Math.round(n.trust)})<div class="bar-bg"><div class="bar-fill" style="width:${Math.max(0,n.trust)}%"></div></div></div>
      <div>Medo (${Math.round(n.fear)})<div class="bar-bg"><div class="bar-fill" style="width:${n.fear}%;background:var(--warn)"></div></div></div>
      <div>Romance (${Math.round(n.romance)})<div class="bar-bg"><div class="bar-fill" style="width:${n.romance}%;background:var(--pink)"></div></div></div>
    </div>
    <div class="form-row inline-row">
      <select id="npcVoiceSel">${vOpts}</select>
      <button class="btn-secondary" onclick="setNPCVoice('${n.id}')">Vincular Voz</button>
    </div>
    <h3 style="font-size:14px;color:var(--cyan);margin-top:14px;">Memórias Persistentes (${mems.length})</h3>
    <div class="inline-row" style="margin-bottom:8px;">
      <input id="newMemTxt" placeholder="Adicionar memória manual para este NPC..." />
      <button class="btn-primary" onclick="addNPCMemory('${n.id}')">Salvar</button>
    </div>
    <div class="list-stack">
      ${mems.map(m => `<div class="item-box">
        <div class="inline-row" style="justify-content:space-between;">
          <span class="muted">Importância ${m.importance}/10 • Fonte: ${m.source}</span>
          <button class="btn-danger" onclick="delMemory(${m.id}, '${n.id}')">Apagar</button>
        </div>
        <div>${m.content}</div>
      </div>`).join('')}
    </div>
  `;
};

window.setNPCVoice = async (npcID) => {
  const voice_profile_id = document.getElementById('npcVoiceSel').value;
  await api(`/api/npcs/${encodeURIComponent(npcID)}/voice`, { method: 'POST', body: JSON.stringify({ voice_profile_id }) });
  loadNPCs();
};
window.addNPCMemory = async (npcID) => {
  const content = document.getElementById('newMemTxt').value.trim();
  if (!content) return;
  await api(`/api/npcs/${encodeURIComponent(npcID)}/memories`, { method: 'POST', body: JSON.stringify({ content, importance: 7 }) });
  selectNPC(npcID);
};
window.delMemory = async (memID, npcID) => {
  await api(`/api/memories/${memID}`, { method: 'DELETE' });
  selectNPC(npcID);
};

async function loadWorldData() {
  const [feed, news, gossip] = await Promise.all([
    api('/api/world/feed'),
    api('/api/world/news'),
    api('/api/world/gossip'),
  ]);
  state.posts = feed.posts || [];
  state.news = news.articles || [];
  state.gossip = gossip.gossip || [];
  renderSocial();
  renderNews();
  renderGossipGraph();
}

function renderSocial() {
  const el = document.getElementById('socialFeed');
  if (state.posts.length === 0) {
    el.innerHTML = '<p class="muted">Nenhum post ainda. Dispare um evento ou explore Leonida.</p>';
    return;
  }
  el.innerHTML = state.posts.map(p => `
    <div class="item-box">
      <strong>${p.author_name}</strong> <span class="muted">${p.handle} • ${p.zone}</span>
      <p style="margin:6px 0;">${p.body}</p>
      <div class="inline-row">
        <button class="btn-secondary" onclick="likePost(${p.id})">${p.player_liked ? 'Curtido' : 'Curtir'} (${p.likes})</button>
        <input id="cmt-${p.id}" placeholder="Comentar..." />
        <button class="btn-primary" onclick="commentPost(${p.id})">OK</button>
      </div>
      ${(p.comments || []).map(c => `<div class="muted" style="margin-top:4px;"><strong>${c.author_name}:</strong> ${c.body}</div>`).join('')}
    </div>
  `).join('');
}

window.likePost = async (id) => {
  await api(`/api/world/feed/${id}/like`, { method: 'POST' });
  loadWorldData();
};
window.commentPost = async (id) => {
  const body = document.getElementById(`cmt-${id}`).value.trim();
  if (!body) return;
  await api(`/api/world/feed/${id}/comment`, { method: 'POST', body: JSON.stringify({ body }) });
  loadWorldData();
};

function renderNews() {
  const el = document.getElementById('newsFeed');
  if (state.news.length === 0) {
    el.innerHTML = '<p class="muted">Nenhum boletim do Leonida News ainda.</p>';
    return;
  }
  el.innerHTML = state.news.map(a => `
    <div class="item-box">
      ${a.is_breaking ? '<span class="badge badge-err">URGENTE</span>' : ''}
      <strong>${a.headline}</strong>
      <div class="muted">${a.zone} • Severidade ${a.severity}</div>
      <p style="margin:6px 0 0;font-size:13px;">${a.body}</p>
    </div>
  `).join('');
}

function renderGossipGraph() {
  const svg = document.getElementById('gossipSvg');
  const list = document.getElementById('gossipList');
  if (state.gossip.length === 0) {
    svg.innerHTML = '<text x="30" y="45" fill="#93a1c8" font-size="14">Nenhuma fofoca propagada ainda. Dispare um evento acima para ver o grafo.</text>';
    list.innerHTML = '';
    return;
  }
  const nodes = new Map();
  const edges = [];
  state.gossip.slice(0, 3).forEach((g) => {
    nodes.set(g.origin_npc_id, { id: g.origin_npc_id, name: g.origin_npc_name || g.origin_npc_id, root: true });
    (g.edges || []).forEach(e => {
      nodes.set(e.source_npc_id, { id: e.source_npc_id, name: e.source_npc_name || e.source_npc_id });
      nodes.set(e.target_npc_id, { id: e.target_npc_id, name: e.target_npc_name || e.target_npc_id });
      edges.push(e);
    });
  });
  const arr = Array.from(nodes.values());
  const pos = new Map();
  arr.forEach((n, idx) => {
    const x = 90 + (idx % 5) * 185;
    const y = 75 + Math.floor(idx / 5) * 120;
    pos.set(n.id, { x, y });
  });
  let out = '';
  edges.forEach(e => {
    const a = pos.get(e.source_npc_id);
    const b = pos.get(e.target_npc_id);
    if (a && b) {
      out += `<line x1="${a.x}" y1="${a.y}" x2="${b.x}" y2="${b.y}" stroke="#ff2e93" stroke-width="2" stroke-opacity="0.7" />`;
      out += `<text x="${(a.x+b.x)/2}" y="${(a.y+b.y)/2 - 6}" fill="#93a1c8" font-size="10">hop ${e.hop_count} (${Math.round(e.believability*100)}%)</text>`;
    }
  });
  arr.forEach(n => {
    const p = pos.get(n.id);
    const fill = n.root ? '#ff2e93' : '#00e5ff';
    out += `<circle cx="${p.x}" cy="${p.y}" r="18" fill="${fill}" fill-opacity="0.25" stroke="${fill}" stroke-width="2" />`;
    out += `<text x="${p.x}" y="${p.y + 32}" text-anchor="middle" fill="#eef2ff" font-size="12">${n.name}</text>`;
  });
  svg.innerHTML = out;
  list.innerHTML = state.gossip.map(g => `<div class="item-box"><strong>${g.topic.toUpperCase()}</strong> por ${g.origin_npc_name}: ${g.summary} (${(g.edges || []).length} propagações)</div>`).join('');
}

async function loadSMS(npcID) {
  const data = await api(`/api/phone/messages?npc_id=${encodeURIComponent(npcID)}`);
  const box = document.getElementById('smsHistory');
  box.innerHTML = (data.messages || []).map(m =>
    `<div class="sms-msg ${m.sender === 'player' ? 'player' : 'npc'}">${m.body}</div>`
  ).join('');
  box.scrollTop = box.scrollHeight;
}

// Event bindings
document.getElementById('addKeyBtn').addEventListener('click', async () => {
  await api('/api/keys', {
    method: 'POST',
    body: JSON.stringify({
      provider_id: document.getElementById('keyProvider').value,
      label: document.getElementById('keyLabel').value,
      api_key: document.getElementById('keySecret').value,
    }),
  });
  document.getElementById('keySecret').value = '';
  state.pool = await api('/api/keys');
  renderKeys();
});

document.getElementById('densitySlider').addEventListener('input', (e) => {
  document.getElementById('densityVal').textContent = e.target.value + '%';
});
document.getElementById('volSlider').addEventListener('input', (e) => {
  document.getElementById('volVal').textContent = e.target.value + '%';
});

document.getElementById('saveCfgBtn').addEventListener('click', async () => {
  await api('/api/config', {
    method: 'POST',
    body: JSON.stringify({
      city_life_density: Number(document.getElementById('densitySlider').value),
      ambient_voice_enabled: document.getElementById('ambientVoiceChk').checked,
      mic_device_id: Number(document.getElementById('micSelect').value),
      language: document.getElementById('langSelect').value,
      master_volume: Number(document.getElementById('volSlider').value) / 100,
    }),
  });
});

document.getElementById('discoverModelsBtn').addEventListener('click', async () => {
  const provID = document.getElementById('discoverProvSel').value;
  const st = document.getElementById('discoverStatus');
  st.textContent = `Consultando modelos ao vivo em ${provID}...`;
  try {
    const res = await api(`/api/providers/${encodeURIComponent(provID)}/models`);
    const models = res.models || [];
    document.getElementById('discoveredModelsList').innerHTML = models.map(m => `<option value="${m}"></option>`).join('');
    st.textContent = `${models.length} modelos detectados em ${provID}: ${models.slice(0, 8).join(', ')}${models.length > 8 ? '...' : ''}`;
  } catch (e) {
    st.textContent = `Falha ao detectar modelos (${provID}): ${e.message}`;
  }
});

document.getElementById('testMicBtn').addEventListener('click', async () => {
  await api('/api/mic/test', { method: 'POST' });
});

document.getElementById('quickChatBtn').addEventListener('click', async () => {
  const inp = document.getElementById('quickChatInput');
  const txt = inp.value.trim();
  if (!txt) return;
  inp.value = '';
  await api('/api/dialogue/text', { method: 'POST', body: JSON.stringify({ text: txt, npc_id: state.selectedNPC || '' }) });
});

document.getElementById('addVoiceBtn').addEventListener('click', async () => {
  await api('/api/voices', {
    method: 'POST',
    body: JSON.stringify({
      display_name: document.getElementById('vName').value,
      provider: document.getElementById('vProvider').value,
      provider_voice_id: document.getElementById('vProvID').value,
      gender: document.getElementById('vGender').value,
      style_prompt: document.getElementById('vStyle').value,
      clone_wav_dir: document.getElementById('vCloneDir').value,
    }),
  });
  const v = await api('/api/voices');
  state.voices = v.voices || [];
  renderVoices();
});

document.getElementById('simEvBtn').addEventListener('click', async () => {
  await api('/api/world/event', {
    method: 'POST',
    body: JSON.stringify({
      event_type: document.getElementById('simEvType').value,
      zone: document.getElementById('simEvZone').value,
      summary: document.getElementById('simEvSummary').value,
      severity: 4,
    }),
  });
  loadWorldData();
});

document.getElementById('smsNpcSelect').addEventListener('change', (e) => loadSMS(e.target.value));
document.getElementById('smsSendBtn').addEventListener('click', async () => {
  const npcID = document.getElementById('smsNpcSelect').value;
  const inp = document.getElementById('smsInput');
  const body = inp.value.trim();
  if (!npcID || !body) return;
  inp.value = '';
  await api('/api/phone/messages', { method: 'POST', body: JSON.stringify({ npc_id: npcID, body }) });
  loadSMS(npcID);
});

connectWS();
loadAll();
