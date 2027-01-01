"""Start one AirDrop test on a Z 7II and print its results.

Needs a pair built with --airdrop-console, on a trusted computer.
The camera waits for this tool to close its USB session, runs the test, and
stops when any program opens a new session. Close other camera software."""
import argparse
import json
import secrets
import struct
import subprocess
import sys
import time
from zlib import crc32

from usb_scheduler import usb_operation
from z72_log import SNAPSHOT, read
from z72_usb import Camera

OPCODE = 0x94E2
STATUS, RUN = 0, 1
KINDS = {'send': 1, 'listen': 2, 'announce': 3}
DONE = 7                # SEND_DONE in send_ipc.h
NAME_BYTES = 16         # MTA_PEER_NAME_BYTES
STARTUP = 12            # Quiet USB, then radio power, start and stop.
ACCEPTING = 90          # Search, and up to 60 s to accept.
SENDING = 40            # A photo of 10 MB at a quarter of the usual speed.
PHOTOS = 16             # MTA_SEND_FILES in send_ipc.h


def shown_name(name):
    """The camera shows a receiver's name up to its last whole character."""
    shown = b''
    for character in name:
        character = character.encode()
        if len(shown) + len(character) > NAME_BYTES:
            break
        shown += character
    return shown


def request(camera, *params):
    reply = camera.request(OPCODE, params, data_in=True)
    if len(reply) != 16 or reply[:4] != b'ZAD2':
        raise RuntimeError('Unexpected AirDrop reply. Check the running pair.')
    return dict(zip(('phase', 'outcome', 'token'), struct.unpack('<3I', reply[4:])))


def results(camera, token):
    """The finished job's lines from the diagnostic log, as numbers."""
    _, data = read(camera, SNAPSHOT)
    section, values = None, {}
    for line in (data or b'').decode('utf-8', 'replace').splitlines():
        if line.startswith('['):
            section = line.strip('[]')
        elif section == 'android_mta_send' and '=' in line:
            key, value = line.split('=', 1)
            values[key.strip()] = int(value, 0)
    if values.get('airdrop_token') != token:
        raise RuntimeError('The camera has no results for this test.')
    return {key: value for key, value in values.items()
            if key.startswith(('radio_', 'wlan_')) or key in
            ('outcome', 'aux_outcome', 'peers', 'job_stage', 'status_bytes', 'streamed_bytes', 'stream_ms',
             'download_ms', 'integrity_stage', 'cancel_requested')}


def run(args):
    if args.kind == 'status':
        with Camera() as camera:
            return request(camera, STATUS)
    token = secrets.randbelow(0xffffffff) + 1
    receiver = crc32(shown_name(args.to)) if args.kind == 'send' else 0
    amount = args.photos if args.kind == 'send' else args.seconds
    with Camera() as camera:
        if request(camera, STATUS)['phase'] != DONE:
            raise RuntimeError('A transfer is running on the camera.')
        request(camera, RUN, KINDS[args.kind] | args.channel << 8, amount, receiver, token)
    print(f'Started. Checking in {args.wait} s.', file=sys.stderr, flush=True)
    time.sleep(args.wait)
    with Camera() as camera:
        deadline = time.monotonic() + 40
        while (state := request(camera, STATUS))['phase'] != DONE:
            if time.monotonic() > deadline:
                raise RuntimeError(f'The camera is still busy: {state}. Restart it before the next test.')
            time.sleep(.5)
        return results(camera, token)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('kind', choices=('status', *KINDS),
                        help='listen and announce only test the radio. send transfers photos.')
    parser.add_argument('--channel', type=int, choices=(6, 44, 149), default=0, help='Default: the camera chooses.')
    parser.add_argument('--seconds', type=int, default=3, help='Radio time for listen and announce (1-60).')
    parser.add_argument('--photos', type=int, default=1, help=f'How many to send, the newest first (1-{PHOTOS}).')
    parser.add_argument('--to', help="Receiver's name for send. Default: this Mac's name.")
    parser.add_argument('--wait', type=int, help='Seconds before reading the results. This ends a running test.')
    args = parser.parse_args()
    if not 1 <= args.seconds <= 60:
        parser.error('--seconds must be 1 to 60.')
    if not 1 <= args.photos <= PHOTOS:
        parser.error(f'--photos must be 1 to {PHOTOS}.')
    if args.kind == 'send' and not args.to:
        args.to = subprocess.run(['scutil', '--get', 'ComputerName'], check=True, capture_output=True,
                                 text=True).stdout.rstrip('\n')
    if args.wait is None:
        args.wait = ACCEPTING + SENDING * args.photos if args.kind == 'send' else args.seconds + STARTUP
    try:
        with usb_operation(f'AirDrop {args.kind}'):
            result = run(args)
    except (RuntimeError, OSError, ImportError) as error:
        print(json.dumps({'ok': False, 'error': str(error)}))
        return 1
    ok = args.kind == 'status' or not result['outcome']
    print(json.dumps({'ok': ok, **result}))
    return int(not ok)


if __name__ == '__main__':
    raise SystemExit(main())
