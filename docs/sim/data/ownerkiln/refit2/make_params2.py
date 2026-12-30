"""Builds final_params2.json from the fit results: nominal = fitG (all structural values free, hold weighted x3), low / high = nominal with the growth of the extra losses above 950 C x0.55 / x1.33,
asrun = refit with the loss growth pinned to the T^4 law (xgrow 1) and the nominal's wall values, offsets and capacities pinned."""
import json, sys
g = json.load(open(sys.argv[1])); a = json.load(open(sys.argv[2]))
cur = {'i0': [14.884, 14.634, 13.546], 'slope': [0.000302, 0.000494, 0.000238]}
p = {'names': g['names'], 'values': g['values'], 'Ta': 23.2, 'current': cur, 'power_note': 'I(T) = i0 - slope x T per zone (bottom, mid, top) from the zone_amps of the run; 240 V assumed',
     'brackets': {
         'nom': {'rms': round(g['rms_unweighted'], 2), 'note': 'best fit', 'xg950': 1.0, 'pins': {'xg950': 1.0}},
         'low': {'rms': round(g['rms_unweighted'], 2), 'note': 'best fit, growth of the extra losses above 950 C x0.55', 'xg950': 0.55, 'pins': {'xg950': 0.55}},
         'high': {'rms': round(g['rms_unweighted'], 2), 'note': 'best fit, growth of the extra losses above 950 C x1.33', 'xg950': 1.33, 'pins': {'xg950': 1.33}},
         'asrun': {'rms': round(a['rms_unweighted'], 2), 'note': 'refit with the loss growth above 600 C pinned to the T^4 law (xgrow 1)', 'names': a['names'], 'values': a['values'], 'xg950': 1.0, 'pins': dict(a['pins'], xg950=1.0)}}}
json.dump(p, open('final_params2.json', 'w'), indent=1)
