#ifndef RIGSERVER_H
#define RIGSERVER_H

#include <QObject>

#include <QDebug>
#include <QHostAddress>

#include "packettypes.h"
#include "rigidentities.h"
#include "rigcommander.h"
#include "rtpaudio.h"

// Stored as UserType in the settings file, so the values must not change.
enum serverUserType : quint8 {
    serverUserAdmin = 0,
    serverUserNormal = 1,
    serverUserNoTx = 2,
    // The account is kept but cannot log in.
    serverUserDisabled = 3
};

struct SERVERUSER {
	QString username;
	QString password;
	quint8 userType;
};


struct RIGCONFIG {
	QString serialPort;
	quint32 baudRate;
    quint16 civAddr;
	bool civIsRadioModel;
	bool hasWiFi = false;
	bool hasEthernet=false;
    pttType_t pttType=pttCIV;
	audioSetup rxAudioSetup;
	audioSetup txAudioSetup;    
	QString modelName;
	QString rigName;
#pragma pack(push, 1)
	union {
		struct {
			quint8 unused[7];        // 0x22
			quint16 commoncap;      // 0x27
			quint8 unusedb;           // 0x29
			quint8 macaddress[6];     // 0x2a
        };
		quint8 guid[GUIDLEN];                  // 0x20
	};
#pragma pack(pop)
	bool rigAvailable=false;
    rigCapabilities* rigCaps = nullptr;
	rigCommander* rig = nullptr;
	QThread* rigThread = nullptr;
    audioHandlerBase* rxaudio = nullptr;
	QThread* rxAudioThread = nullptr;
    audioHandlerBase* txaudio = nullptr;
	QThread* txAudioThread = nullptr;
	QTimer* rxAudioTimer = nullptr;
	QTimer* connectTimer = nullptr;
    rtpAudio* rtp = nullptr;
    QThread* rtpThread = nullptr;
    quint8 waterfallFormat;
     quint64 queueInterval=1000;
    // wfserver only: reach this radio over its network (LAN) interface
    // instead of a serial port, using lanPrefs.
    bool lan = false;
    udpPreferences lanPrefs;
    quint16 lanLatency = 0; // ms, 0 when LanLatency is not set
    // The audio formats asked of the radio (LanRxAudioFormat, LanTxAudioFormat).
    quint8 lanRxCodec = 0x04; // LPCM 16-bit, 1 channel
    quint8 lanTxCodec = 0x04;
};


struct SERVERCONFIG {
	bool enabled;
    bool disableUI;
    // Only honoured while the server is enabled: unattended servers keep
    // retrying the serial port without a modal warning.
    bool suppressSerialWarnings = false;
	// The server's radio is itself reached over the network, so its audio
	// comes from the radio connection rather than from local audio devices.
	bool lan = false;
	quint16 controlPort;
	quint16 civPort;
	quint16 audioPort;
    quint16 scopePort;
    QString listenAddress;
	int audioOutput;
	int audioInput;
	quint8 resampleQuality;
	quint32 baudRate;
	QList <SERVERUSER> users;
	QList <RIGCONFIG*> rigs;
};
Q_DECLARE_METATYPE(SERVERCONFIG)

enum prefServerItem {
    s_enabled = 1 << 0,
    s_disableui = 1 << 1,
    s_lan = 1 << 2,
    s_controlPort = 1 << 3,
    s_civPort = 1 << 4,
    s_audioPort = 1 << 5,
    s_scopePort = 1 << 6,
    s_audioOutput = 1 << 7,
    s_audioInput = 1 << 8,
    s_resampleQuality = 1 << 9,
    s_baudRate = 1 << 10,
    s_users = 1 << 11,
    s_rigs = 1 << 12,
    s_listenAddress = 1 << 13,
    s_suppressSerialWarnings = 1 << 14,
    s_all = 1 << 15
};

Q_DECLARE_FLAGS(prefServerItems, prefServerItem)
Q_FLAGS(prefServerItems)


class rigServer : public QObject
{
	Q_OBJECT

public:
    explicit rigServer(SERVERCONFIG* config, QObject* parent = nullptr);
    ~rigServer();

public slots:
    virtual void init();
    virtual void dataForServer(QByteArray);
    virtual void receiveScopeData(QByteArray);
    virtual void receiveAudioData(const audioPacket &data);

    void receiveRigCaps(rigCapabilities* caps);

public:
    // Replaces the server's copy of the user list. Call on the server's
    // thread. Clients whose user was removed or disabled are disconnected.
    void setUsers(const QList<SERVERUSER>& users);

signals:
    // Emitted at the end of init(): ok is false when a port could not be bound.
    void listening(bool ok, QString error);
    // A client logged in, or a logged-in client went away for any reason.
    void userLoggedIn(QString username, QString address);
    void userLoggedOut(QString username, QString address);

	void haveDataFromServer(QByteArray);
    void haveAudioData(audioPacket data);
	void haveNetworkStatus(networkStatus);
    void requestRxAudioForGuid(QByteArray guid, quint8 codec, quint32 sampleRate);
    void releaseRxAudioForGuid(QByteArray guid);

	void setupTxAudio(audioSetup);
	void setupRxAudio(audioSetup);

protected:
	SERVERCONFIG *config;
    // The server thread's copy of config->users, so logins never read the
    // list while the settings dialog changes it.
    QList<SERVERUSER> users;
    // The user with this name, unless there is none or it is disabled.
    const SERVERUSER* findLoginUser(const QString& username) const;
    // Disconnects clients whose user may no longer log in.
    virtual void dropUnauthorizedClients();
    cachingQueue *queue;
    networkStatus status;
    // The address to bind: one interface, or a wildcard for all interfaces.
    QHostAddress serverListenAddress() const;
    // True when the configured listen address selects every interface.
    bool serverListensOnAllInterfaces() const;
    // A concrete local address for the server's endpoint IDs and MAC, even
    // when binding to all interfaces.
    QHostAddress serverIdentityAddress() const;
    // The bind address as shown in logs and error messages.
    QString serverListenAddressText(const QHostAddress& address) const;
    QString serverListenHardwareAddress(const QHostAddress& address) const;
    quint32 serverEndpointId(const QHostAddress& address, quint16 port) const;

private:
    QHostAddress automaticListenAddress() const;
    // rigServer should have no private vars as it is only ever subclassed.

};


#endif // RIGSERVER_H
