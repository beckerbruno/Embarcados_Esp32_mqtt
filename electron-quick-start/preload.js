const { contextBridge, ipcRenderer } = require('electron')

// Expõe APIs seguras para o renderer via contextBridge
contextBridge.exposeInMainWorld('mqttAPI', {
  connect:    (brokerUrl) => ipcRenderer.invoke('mqtt:connect', { brokerUrl }),
  disconnect: ()          => ipcRenderer.invoke('mqtt:disconnect'),
  publish:    (topic, message) => ipcRenderer.invoke('mqtt:publish', { topic, message }),

  // Registra listener para mensagens recebidas
  onMessage: (callback) => {
    ipcRenderer.removeAllListeners('mqtt:message')
    ipcRenderer.on('mqtt:message', (_event, data) => callback(data))
  },

  // Registra listener para mudanças de status da conexão
  onStatus: (callback) => {
    ipcRenderer.removeAllListeners('mqtt:status')
    ipcRenderer.on('mqtt:status', (_event, data) => callback(data))
  },

  // Remove todos os listeners (útil ao fechar)
  cleanup: () => {
    ipcRenderer.removeAllListeners('mqtt:message')
    ipcRenderer.removeAllListeners('mqtt:status')
  }
})

contextBridge.exposeInMainWorld('fileAPI', {
  saveTemperature: (data) => ipcRenderer.invoke('file:saveTemperature', { data })
})
