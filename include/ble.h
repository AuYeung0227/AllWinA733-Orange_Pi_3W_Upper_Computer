#ifndef BLE_H
#define BLE_H

#include <dbus/dbus.h> /* BlueZ ���û�̬ C ���߽ӿڡ� */
#include <signal.h> /* sig_atomic_t �����ź��˳���־�� */
#include <stdint.h> /* �����ֽ��� MTU �Ĺ̶����ȡ� */

struct ble_link {
    DBusConnection *bus; /* �����̷߳��ʵ�˽���������ӡ� */
    char adapter[96]; /* �û�ָ�� HCI ��Ӧ�� BlueZ ����·���� */
    char device[256]; /* ��ȷĿ���豸�Ķ���·���� */
    char audio[512], codec[512], control[512]; /* �Ѻ���Ŀ������ڵ����������� */
    int notify_fd; /* AcquireNotify ���ص�֪ͨ socket���ɱ������Ĺرա� */
    unsigned int mtu; /* ʵ�ʷ��ص�Э�� MTU������Ԥ��ֵ�� */
    DBusPendingCall *pending_control; /* ����Ӧ���첽�ȴ�������������Ƶ��ȡ�� */
    int discovering, owns_connection; /* ֻ���ձ����̽����ķ���/���ӡ� */
};

int ble_open(struct ble_link *link, const char *adapter); /* �����߲����������ѿ����� */
int ble_scan(struct ble_link *link, unsigned int seconds, const volatile sig_atomic_t *stop); /* ��ʱ���ּ����۾��� */
int ble_connect(struct ble_link *link, const char *address, const volatile sig_atomic_t *stop); /* ���ַ���ȡ����Ƶ FD�� */
int ble_control(struct ble_link *link, uint8_t command); /* ����Ӧд�뵥�������ֽڡ� */
int ble_control_result(struct ble_link *link); /* ��ѭ����������Ӧ�𣬲������ȴ��� */
void ble_close(struct ble_link *link); /* ����ȡ����Դ�ͷ� FD�����Ӻ����ߡ� */

#endif
