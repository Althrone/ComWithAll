#ifndef CSERIALPORT_CAPI_H
#define CSERIALPORT_CAPI_H
/*
 * libcserialport.dll 的 C 语言 API 声明(导入)。
 * 对应 CSerialPort 官方 bindings/c/cserialport.h。
 */
#include <stdint.h>

typedef uintptr_t i_handle_t;

struct SerialPortInfo {
    char portName[256];
    char description[256];
    char hardwareId[256];
};
struct SerialPortInfoArray {
    struct SerialPortInfo *portInfo;
    unsigned int size;
};

/* 参数枚举(数值与 CSerialPort 一致) */
#define CSP_PARITY_NONE  0
#define CSP_PARITY_ODD   1
#define CSP_PARITY_EVEN  2
#define CSP_PARITY_MARK  3
#define CSP_PARITY_SPACE 4

#define CSP_STOP_ONE        1
#define CSP_STOP_TWO        2
#define CSP_STOP_ONE_HALF   3

#define CSP_FLOW_NONE      0
#define CSP_FLOW_HARDWARE  1
#define CSP_FLOW_SOFTWARE  2

#define CSP_MODE_ASYNC  0
#define CSP_MODE_SYNC   1

#ifdef __cplusplus
extern "C" {
#endif

void CSerialPortAvailablePortInfosMalloc(struct SerialPortInfoArray *portInfoArray);
void CSerialPortAvailablePortInfosFree(struct SerialPortInfoArray *portInfoArray);

i_handle_t CSerialPortMalloc(void);
void CSerialPortFree(i_handle_t handle);

void CSerialPortInit(i_handle_t handle, const char *portName, int baudRate,
                     int parity, int dataBits, int stopbits,
                     int flowControl, unsigned int readBufferSize);
void CSerialPortSetOperateMode(i_handle_t handle, int operateMode);
int  CSerialPortOpen(i_handle_t handle);
void CSerialPortClose(i_handle_t handle);
int  CSerialPortIsOpen(i_handle_t handle);

int  CSerialPortReadData(i_handle_t handle, void *data, int size);
int  CSerialPortReadAllData(i_handle_t handle, void *data);
int  CSerialPortWriteData(i_handle_t handle, const void *data, int size);

unsigned int CSerialPortGetReadBufferUsedLen(i_handle_t handle);
void CSerialPortSetDebugModel(i_handle_t handle, int isDebug);
int  CSerialPortFlushBuffers(i_handle_t handle);
int  CSerialPortFlushReadBuffers(i_handle_t handle);
int  CSerialPortFlushWriteBuffers(i_handle_t handle);

int         CSerialPortGetLastError(i_handle_t handle);
const char *CSerialPortGetLastErrorMsg(i_handle_t handle);
const char *CSerialPortGetErrorMsg(int code);
void        CSerialPortClearError(i_handle_t handle);

void        CSerialPortSetPortName(i_handle_t handle, const char *portName);
const char *CSerialPortGetPortName(i_handle_t handle);
void        CSerialPortSetBaudRate(i_handle_t handle, int baudRate);
int         CSerialPortGetBaudRate(i_handle_t handle);
void        CSerialPortSetParity(i_handle_t handle, int parity);
int         CSerialPortGetParity(i_handle_t handle);
void        CSerialPortSetDataBits(i_handle_t handle, int dataBits);
int         CSerialPortGetDataBits(i_handle_t handle);
void        CSerialPortSetStopBits(i_handle_t handle, int stopbits);
int         CSerialPortGetStopBits(i_handle_t handle);
void        CSerialPortSetFlowControl(i_handle_t handle, int flowControl);
int         CSerialPortGetFlowControl(i_handle_t handle);
void        CSerialPortSetReadBufferSize(i_handle_t handle, unsigned int size);
unsigned int CSerialPortGetReadBufferSize(i_handle_t handle);
void        CSerialPortSetDtr(i_handle_t handle, int set);
void        CSerialPortSetRts(i_handle_t handle, int set);
const char *CSerialPortGetVersion(i_handle_t handle);
void        CSerialPortSetReadIntervalTimeout(i_handle_t handle, unsigned int msecs);
unsigned int CSerialPortGetReadIntervalTimeout(i_handle_t handle);

#ifdef __cplusplus
}
#endif

#endif /* CSERIALPORT_CAPI_H */
