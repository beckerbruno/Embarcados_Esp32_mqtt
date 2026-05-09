const { app, BrowserWindow, ipcMain, dialog } = require('electron')
const path = require('node:path')
const fs   = require('node:fs')
const mqtt = require('mqtt')

let mainWindow  = null
let mqttClient  = null

// ============================================================
// Janela principal
// ============================================================
function createWindow() {
  mainWindow = new BrowserWindow({
    width:  1280,
    height: 800,
    minWidth:  900,
    minHeight: 600,
    title: 'T2 – Supervisório MQTT',
    webPreferences: {
      preload: path.join(__dirname, 'preload.js'),
      contextIsolation: true,
      nodeIntegration: false
    }
  })

  mainWindow.loadFile('index.html')

  mainWindow.on('close', (e) => {
    // Fecha o cliente MQTT antes de encerrar
    if (mqttClient) {
      mqttClient.end(true)
      mqttClient = null
    }
  })
}

app.whenReady().then(() => {
  createWindow()
  app.on('activate', () => {
    if (BrowserWindow.getAllWindows().length === 0) createWindow()
  })
})

app.on('window-all-closed', () => {
  if (mqttClient) {
    mqttClient.end(true)
    mqttClient = null
  }
  if (process.platform !== 'darwin') app.quit()
})

// ============================================================
// IPC – Conectar ao broker
// ============================================================
ipcMain.handle('mqtt:connect', async (_event, { brokerUrl }) => {
  // Encerra cliente anterior, se existir
  if (mqttClient) {
    mqttClient.end(true)
    mqttClient = null
  }

  return new Promise((resolve) => {
    mqttClient = mqtt.connect(brokerUrl, {
      connectTimeout: 8000,
      reconnectPeriod: 0  // sem reconexão automática – o usuário controla
    })

    mqttClient.once('connect', () => {
      // Subscreve nos tópicos dos sensores
      const topics = ['galpao1/temperatura', 'galpao1/presenca', 'galpao1/luminosidade', 'galpao1/ultrassom', 'galpao1/status', 'galpao1/alarme']
      mqttClient.subscribe(topics, (err) => {
        if (err) {
          console.error('[MQTT] Erro na subscrição:', err.message)
        } else {
          console.log('[MQTT] Subscrito em:', topics.join(', '))
        }
      })

      if (mainWindow) mainWindow.webContents.send('mqtt:status', { connected: true })
      resolve({ success: true })
    })

    mqttClient.once('error', (err) => {
      console.error('[MQTT] Erro:', err.message)
      if (mainWindow) mainWindow.webContents.send('mqtt:status', { connected: false, error: err.message })
      resolve({ success: false, error: err.message })
    })

    mqttClient.on('message', (topic, message) => {
      if (mainWindow) {
        mainWindow.webContents.send('mqtt:message', {
          topic,
          message: message.toString()
        })
      }
    })

    mqttClient.on('close', () => {
      if (mainWindow) mainWindow.webContents.send('mqtt:status', { connected: false })
    })

    mqttClient.on('offline', () => {
      if (mainWindow) mainWindow.webContents.send('mqtt:status', { connected: false })
    })
  })
})

// ============================================================
// IPC – Desconectar
// ============================================================
ipcMain.handle('mqtt:disconnect', async () => {
  if (mqttClient) {
    mqttClient.end(true)
    mqttClient = null
  }
  return { success: true }
})

// ============================================================
// IPC – Publicar mensagem
// ============================================================
ipcMain.handle('mqtt:publish', async (_event, { topic, message }) => {
  if (!mqttClient || !mqttClient.connected) {
    return { success: false, error: 'Não conectado ao broker' }
  }
  mqttClient.publish(topic, String(message))
  return { success: true }
})

// ============================================================
// IPC – Salvar temperaturas em arquivo .txt
// ============================================================
ipcMain.handle('file:saveTemperature', async (_event, { data }) => {
  const { filePath, canceled } = await dialog.showSaveDialog(mainWindow, {
    title:       'Salvar Temperaturas',
    defaultPath: 'temperaturas.txt',
    filters: [{ name: 'Arquivo de Texto', extensions: ['txt'] }]
  })

  if (canceled || !filePath) {
    return { success: false, error: 'Cancelado pelo usuário' }
  }

  // Formato: data, hora, temperatura
  const linhas = data.map(d => `${d.date}, ${d.time}, ${d.temp}`).join('\n')
  await fs.promises.writeFile(filePath, linhas, 'utf8')
  return { success: true, filePath }
})
