// Ngưỡng và màu dùng chung cho bản đồ, danh sách trạm và thanh trên cùng.
export const SEVERITY = {
  SAFE: { color: '#06b6d4', label: '<20cm (An toàn)' },
  ALERT: { color: '#facc15', label: '20–35cm (Cảnh báo)' },
  WARNING: { color: '#ff7b00', label: '35–50cm (Nguy cơ)' },
  CRITICAL: { color: '#ff0055', label: '≥50cm (Ngập sâu)' },
  SENSOR_FAULT: { color: '#a855f7', label: 'Lỗi cảm biến' },
  OFFLINE: { color: '#94a3b8', label: 'Mất tín hiệu' },
};

export const LEVELS = ['SAFE', 'ALERT', 'WARNING', 'CRITICAL'];
export const FLOODED = ['ALERT', 'WARNING', 'CRITICAL'];
// Chú thích: các mức ngập + trạm còn kết nối nhưng cảm biến lỗi (không có mực nước tin được).
export const LEGEND = [...LEVELS, 'SENSOR_FAULT'];

export function waterColor(cm) {
  if (cm == null) return '#38bdf8';
  return cm >= 50 ? SEVERITY.CRITICAL.color : cm >= 35 ? SEVERITY.WARNING.color
    : cm >= 20 ? SEVERITY.ALERT.color : '#38bdf8';
}
