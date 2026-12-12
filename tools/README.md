# Tools

## n64ctl.py

Minimal USB CDC client for the line protocol.

```bash
python -m pip install pyserial
./tools/n64ctl.py /dev/ttyACM0 ping
./tools/n64ctl.py /dev/ttyACM0 state
./tools/n64ctl.py /dev/ttyACM0 set 8000 0 0   # A pressed, stick centered
./tools/n64ctl.py /dev/ttyACM0 press START
./tools/n64ctl.py /dev/ttyACM0 neutral
```

Button bits for `SET <btn_hex16> x y`: `A=8000 B=4000 Z=2000 START=1000 DU=0800 DD=0400 DL=0200 DR=0100 L=0020 R=0010 CU=0008 CD=0004 CL=0002 CR=0001`.
