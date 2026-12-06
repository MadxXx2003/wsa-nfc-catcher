#!/system/bin/sh
ARM_FILE=/data/local/tmp/wsa-nfc-catcher.arm

if [ -f "$ARM_FILE" ]; then
    rm -f "$ARM_FILE"
    echo "WSA NFC Catcher: DISARMED (future NFC launches will not be stopped)"
else
    mkdir -p /data/local/tmp
    : > "$ARM_FILE"
    chmod 0644 "$ARM_FILE"
    echo "WSA NFC Catcher: ARMED (the next com.android.nfc launch will stop before app specialization)"
fi
