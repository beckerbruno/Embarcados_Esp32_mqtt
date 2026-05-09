// ============================================================
// Estado da aplicação
// ============================================================
const MAX_TEMP_LEITURAS = 30

const state = {
  conectado:       false,
  monitoramento:   false,   // espelha o estado enviado ao ESP32
  servo:           false,
  temperaturas:    [],      // { date, time, temp }  – últimas 30
  sensores: {
    temperatura: null,
    pir:         null,
    ldr:         null,
    ultrassom:   null
  }
}

// ============================================================
// Referências DOM
// ============================================================
const $ = (id) => document.getElementById(id)

const els = {
  brokerUrl:     $('broker-url'),
  statusBadge:   $('status-badge'),
  btnConectar:   $('btn-conectar'),
  btnDesconectar:$('btn-desconectar'),
  btnMonit:      $('btn-monitoramento'),
  btnServo:      $('btn-servo'),
  btnSalvar:     $('btn-salvar'),
  btnAjuda:      $('btn-ajuda'),
  btnFechar:     $('btn-fechar'),
  btnLimparLog:  $('btn-limpar-log'),
  valTemp:       $('val-temp'),
  valPir:        $('val-pir'),
  valLdr:        $('val-ldr'),
  valDist:       $('val-dist'),
  logList:       $('log-list')
}

// ============================================================
// Log de eventos
// ============================================================
function addLog(msg, tipo = 'info') {
  const cores = { info: '', success: 'text-success', warning: 'text-warning', danger: 'text-danger' }
  const now   = new Date()
  const hora  = now.toLocaleTimeString('pt-BR')
  const li    = document.createElement('li')
  li.className = `list-group-item list-group-item-action py-1 px-2 small ${cores[tipo]}`
  li.textContent = `[${hora}] ${msg}`
  els.logList.prepend(li)

  // Mantém no máximo 100 entradas
  while (els.logList.children.length > 100) {
    els.logList.removeChild(els.logList.lastChild)
  }
}

// ============================================================
// Gráficos Chart.js
// ============================================================

// --- Radar ---
const ctxRadar = $('chart-radar').getContext('2d')
const radarChart = new Chart(ctxRadar, {
  type: 'radar',
  data: {
    labels: ['Temperatura', 'PIR', 'LDR', 'Distância'],
    datasets: [{
      label: 'Sensores',
      data: [0, 0, 0, 0],
      backgroundColor: 'rgba(54, 162, 235, 0.25)',
      borderColor:     'rgba(54, 162, 235, 1)',
      pointBackgroundColor: 'rgba(54, 162, 235, 1)',
      borderWidth: 2
    }]
  },
  options: {
    responsive: true,
    scales: {
      r: {
        min: 0, max: 100,
        ticks: { stepSize: 20 },
        pointLabels: { font: { size: 12 } }
      }
    },
    plugins: {
      legend: { display: false }
    }
  }
})

// --- Temperatura (barras) ---
const ctxTemp = $('chart-temperatura').getContext('2d')
const tempChart = new Chart(ctxTemp, {
  type: 'bar',
  data: {
    labels:   [],
    datasets: [{
      label: 'Temperatura (°C)',
      data:  [],
      backgroundColor: 'rgba(255, 99, 132, 0.5)',
      borderColor:     'rgba(255, 99, 132, 1)',
      borderWidth: 1
    }]
  },
  options: {
    responsive: true,
    scales: {
      y: {
        beginAtZero: false,
        title: { display: true, text: '°C' }
      },
      x: {
        ticks: {
          maxRotation: 45,
          font: { size: 10 }
        }
      }
    },
    plugins: {
      legend: { display: false }
    }
  }
})

// ============================================================
// Normalização para o radar (0–100)
// ============================================================
function normalizar(valor, min, max) {
  if (valor === null || valor === undefined) return 0
  return Math.min(100, Math.max(0, ((valor - min) / (max - min)) * 100))
}

function atualizarRadar() {
  const { temperatura, pir, ldr, ultrassom } = state.sensores
  radarChart.data.datasets[0].data = [
    normalizar(temperatura, 0, 50),       // 0–50°C → 0–100
    pir !== null ? pir * 100 : 0,          // 0 ou 100
    normalizar(ldr, 0, 4095),             // ADC 12 bits
    normalizar(400 - (ultrassom ?? 400), 0, 400) // invertido: perto = alto
  ]
  radarChart.update()
}

// ============================================================
// Atualiza gráfico de temperatura
// ============================================================
function atualizarGraficoTemp() {
  const leituras = state.temperaturas.slice(-MAX_TEMP_LEITURAS)
  tempChart.data.labels   = leituras.map(l => l.time)
  tempChart.data.datasets[0].data = leituras.map(l => parseFloat(l.temp))
  tempChart.update()
}

// ============================================================
// Atualiza os cards de sensores
// ============================================================
function atualizarCards() {
  const { temperatura, pir, ldr, ultrassom } = state.sensores
  els.valTemp.textContent = temperatura !== null ? `${temperatura.toFixed(1)} °C` : '-- °C'
  els.valPir.textContent  = pir !== null
    ? (pir ? '⚠ Movimento detectado!' : 'Sem movimento')
    : '--'
  els.valLdr.textContent  = ldr  !== null ? ldr  : '--'
  els.valDist.textContent = ultrassom !== null ? `${ultrassom.toFixed(1)} cm` : '-- cm'

  // Destaque no PIR
  els.valPir.className = 'sensor-value' + (pir ? ' text-danger fw-bold' : '')
}

// ============================================================
// Processa mensagem MQTT recebida
// ============================================================
function processarMensagem({ topic, message }) {
  const val = parseFloat(message)

  if (topic === 'galpao1/temperatura') {
    if (!isNaN(val)) {
      state.sensores.temperatura = val
      const now  = new Date()
      state.temperaturas.push({
        date: now.toLocaleDateString('pt-BR'),
        time: now.toLocaleTimeString('pt-BR'),
        temp: val.toFixed(1)
      })
      if (state.temperaturas.length > MAX_TEMP_LEITURAS) {
        state.temperaturas = state.temperaturas.slice(-MAX_TEMP_LEITURAS)
      }
      atualizarGraficoTemp()
    }
  } else if (topic === 'galpao1/presenca') {
    const pirVal = parseInt(message, 10)
    state.sensores.pir = isNaN(pirVal) ? null : pirVal
    if (pirVal === 1) addLog('Invasão detectada pelo PIR!', 'danger')
  } else if (topic === 'galpao1/luminosidade') {
    state.sensores.ldr = isNaN(val) ? null : Math.round(val)
  } else if (topic === 'galpao1/ultrassom') {
    state.sensores.ultrassom = isNaN(val) ? null : val
  } else if (topic === 'galpao1/status' || topic === 'galpao1/alarme') {
    const tipoLog = message === 'ALARME' ? 'danger' : message === 'ARMADO' ? 'warning' : 'info'
    addLog(`FSM: ${message}`, tipoLog)
  }

  atualizarCards()
  atualizarRadar()
}

// ============================================================
// UI – estado conectado/desconectado
// ============================================================
function setConectado(conectado) {
  state.conectado = conectado

  if (!conectado) {
    state.sensores     = { temperatura: null, pir: null, ldr: null, ultrassom: null }
    state.monitoramento = false
    state.servo         = false
    atualizarCards()
    atualizarRadar()
    atualizarBotaoMonit()
    atualizarBotaoServo()
  }

  els.statusBadge.className = conectado
    ? 'badge bg-success fs-6'
    : 'badge bg-danger fs-6'
  els.statusBadge.innerHTML = conectado
    ? '<i class="bi bi-wifi"></i> Conectado'
    : '<i class="bi bi-wifi-off"></i> Desconectado'

  els.btnConectar.disabled    =  conectado
  els.btnDesconectar.disabled = !conectado
  els.btnMonit.disabled       = !conectado
  els.btnServo.disabled       = !conectado
  els.btnSalvar.disabled      = !conectado
}

// ============================================================
// Handlers dos botões
// ============================================================

// Conectar
els.btnConectar.addEventListener('click', async () => {
  const url = els.brokerUrl.value.trim()
  if (!url) { addLog('Informe a URL do broker.', 'warning'); return }

  els.btnConectar.disabled = true
  addLog(`Conectando a ${url}...`)

  const resultado = await window.mqttAPI.connect(url)
  if (!resultado.success) {
    addLog(`Erro ao conectar: ${resultado.error}`, 'danger')
    els.btnConectar.disabled = false
  }
})

// Desconectar
els.btnDesconectar.addEventListener('click', async () => {
  await window.mqttAPI.disconnect()
  setConectado(false)
  addLog('Desconectado do broker.')
})

// Monitoramento toggle
function atualizarBotaoMonit() {
  els.btnMonit.innerHTML = state.monitoramento
    ? '<i class="bi bi-pause-circle"></i> Monitoramento: ON'
    : '<i class="bi bi-play-circle"></i> Monitoramento: OFF'
  els.btnMonit.className = state.monitoramento
    ? 'btn btn-success btn-sm'
    : 'btn btn-outline-success btn-sm'
}

els.btnMonit.addEventListener('click', async () => {
  state.monitoramento = !state.monitoramento
  const cmd = state.monitoramento ? 'ARMAR' : 'DESARMAR'
  await window.mqttAPI.publish('galpao1/comando/armar', cmd)
  atualizarBotaoMonit()
  addLog(`Monitoramento ${cmd}.`, state.monitoramento ? 'success' : 'info')
})

// Servo toggle
function atualizarBotaoServo() {
  els.btnServo.innerHTML = state.servo
    ? '<i class="bi bi-pause-circle"></i> Servo: ON'
    : '<i class="bi bi-arrow-repeat"></i> Servo: OFF'
  els.btnServo.className = state.servo
    ? 'btn btn-primary btn-sm'
    : 'btn btn-outline-primary btn-sm'
}

els.btnServo.addEventListener('click', async () => {
  state.servo = !state.servo
  const cmd = state.servo ? 'ON' : 'OFF'
  await window.mqttAPI.publish('galpao1/comando/servo', cmd)
  atualizarBotaoServo()
  addLog(`Servo-motor ${cmd}.`, state.servo ? 'success' : 'info')
})

// Salvar temperatura
els.btnSalvar.addEventListener('click', async () => {
  if (state.temperaturas.length === 0) {
    addLog('Nenhuma temperatura registrada para salvar.', 'warning')
    return
  }
  const resultado = await window.fileAPI.saveTemperature(state.temperaturas)
  if (resultado.success) {
    addLog(`Temperaturas salvas em: ${resultado.filePath}`, 'success')
  } else {
    addLog(`Salvar cancelado: ${resultado.error}`, 'warning')
  }
})

// Ajuda
const modalAjuda = new bootstrap.Modal($('modal-ajuda'))
els.btnAjuda.addEventListener('click', () => modalAjuda.show())

// Fechar
els.btnFechar.addEventListener('click', async () => {
  await window.mqttAPI.disconnect()
  window.mqttAPI.cleanup()
  window.close()
})

// Limpar log
els.btnLimparLog.addEventListener('click', () => {
  els.logList.innerHTML = ''
})

// ============================================================
// Listeners MQTT (do processo principal)
// ============================================================
window.mqttAPI.onStatus((data) => {
  setConectado(data.connected)
  if (data.connected) {
    addLog('Conectado ao broker MQTT.', 'success')
  } else if (data.error) {
    addLog(`Conexão encerrada: ${data.error}`, 'danger')
  } else {
    addLog('Desconectado do broker.')
  }
})

window.mqttAPI.onMessage((data) => {
  processarMensagem(data)
})

// ============================================================
// Inicialização
// ============================================================
addLog('Supervisório iniciado. Configure o broker e clique em Conectar.')
