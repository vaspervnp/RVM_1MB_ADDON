-- Machine with a 1MB RAM expansion: loads the addon (and the M4 Board addon, if it is installed),
-- then returns RVM's stock class.
require 'rvm.machine.amstradcpc.devices.mem.ram1mb'
pcall(require, 'rvm.machine.amstradcpc.devices.misc.m4')
return require 'rvm.machine.amstradcpc.cpc6128.spa'
